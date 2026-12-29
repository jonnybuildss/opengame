#include "gl_internal.h"
#include "og/city.h"

/* The programs that run on the graphics card. GLSL() turns their code into text. A string
 * may have at most 4095 characters, so longer programs consist of several. */

#define GLSL(...) #__VA_ARGS__ "\n"
#define PARTS 8

/* Numbers that the shaders share with the rest of the game. */
static const struct { const char *name; int value; } numbers[] = {
    {"LIGHTS", GL_LIGHTS}, {"CASCADES", GL_CASCADES}, {"LAMP_SHADOWS", GL_LAMP_SHADOWS}, {"LOADED", GL_LOADED},
    {"ROOM", GL_LIGHT_ROOM}, {"LAMP", GL_LIGHT_LAMP}, {"HEAD", GL_LIGHT_HEAD}, {"TAIL", GL_LIGHT_TAIL},
    {"SHOW_GROUND", GL_SHOW_GROUND}, {"SHOW_WINDOWS", GL_SHOW_WINDOWS}, {"SHOW_GLASS", GL_SHOW_GLASS},
    {"SHOW_BEACON", GL_SHOW_BEACON},
    {"DETAIL", CL_TRI_DETAIL}, {"EMISSIVE", CL_TRI_EMISSIVE}, {"NIGHT", CL_TRI_NIGHT}, {"SHOP", CL_TRI_SHOP},
    {"GRASS", OG_MAT_GRASS}, {"SOIL", OG_MAT_SOIL}, {"STONE", OG_MAT_STONE}, {"SAND", OG_MAT_SAND},
    {"LEAVES", OG_MAT_LEAVES}, {"SNOW", OG_MAT_SNOW}, {"ROAD", OG_MAT_ROAD}, {"FLOWER", OG_MAT_FLOWER},
    {"ASPHALT", CL_ASPHALT}, {"SIDEWALK", CL_SIDEWALK}, {"CONCRETE", CL_CONCRETE}, {"DARK", CL_DARK},
    {"GLASS_FIRST", CL_GLASS_BLUE}, {"GLASS_LAST", CL_GLASS_LIT}, {"SKIN_FIRST", CL_SKIN_LIGHT},
    {"SKIN_LAST", CL_SKIN_DARK}, {"LAMP_LENS", CL_LAMP}, {"SIGNAL_RED", CL_SIGNAL_RED}, {"SILVER", CL_SILVER},
    {"FLOOR", CL_FLOOR}, {"POOL", OG_MAT_WATER}, {"COUNTRY", OG_COUNTRY_SIZE}, {"BLOCK", OG_CITY_BLOCK},
    {"CITY_EDGE", OG_CITY_EDGE}, {"ROAD_WIDTH", (int)OG_ROAD_HALF}
};

static const char SHARED[] = GLSL(
    struct Light { vec4 place; vec4 color; vec4 cone; };
    layout(std140) uniform Frame {
        mat4 uView;
        mat4 uInverse;
        mat4 uMirror;
        mat4 uCascade[CASCADES];
        mat4 uLamp[LAMP_SHADOWS];
        mat4 uAbove;
        Light uLight[LIGHTS];
        vec4 uCounts;
        vec4 uTexel;
        vec4 uCamera;
        vec4 uEye;
        vec4 uScreen;
        vec4 uSun;
        vec4 uMoon;
        vec4 uLit;
        vec4 uLitColor;
        vec4 uSunColor;
        vec4 uZenith;
        vec4 uHorizon;
        vec4 uAmbient;
        vec4 uWeather;
        vec4 uSky;
        vec4 uMood;
        vec4 uFog;
        vec4 uDrift;
        vec4 uCity;
    };
    uniform sampler2D uNoise;
    uniform sampler2DArrayShadow uAboveMap;

    float hash(vec2 p) {
        vec3 q = fract(vec3(p.xyx) * 0.1031);
        q += dot(q, q.yzx + 33.33);
        return fract((q.x + q.y) * q.z);
    }
    float square(float v) { return v * v; }
    float brightness(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }
);

/* The color of the sky without clouds and stars. Fog has the same color, so distant
 * things disappear into the sky behind them. */
static const char SKY_COLOR[] = GLSL(
    vec3 skyColor(vec3 dir) {
        float up = max(dir.y, 0.0);
        vec3 color = mix(uHorizon.rgb, uZenith.rgb, min(pow(up, 0.55) * 1.08, 1.0));
        float band = exp(-up * 5.0);
        float toward = dot(dir, uSun.xyz);
        float clear = uSun.w * (1.0 - 0.8 * uWeather.x);
        color += uSunColor.rgb * band * pow(max(toward, 0.0), mix(10.0, 4.0, uSky.y)) * (0.06 + 0.4 * uSky.y) * clear;
        color += uSunColor.rgb * pow(max(toward, 0.0), 60.0) * 0.12 * clear;
        color = mix(color, vec3(0.42, 0.24, 0.30), 0.15 * uSky.y * band * max(-toward, 0.0) * clear);
        color += vec3(0.020, 0.013, 0.007) * uSky.x * band * (0.5 + uWeather.x);
        return color + vec3(0.08, 0.10, 0.17) * uSky.z;
    }

    vec3 deepWater() { return mix(vec3(0.010, 0.075, 0.105), vec3(0.002, 0.010, 0.018), uSky.x); }

    vec3 fogged(vec3 color, vec3 rel) {
        vec3 way = rel - uEye.xyz;
        float far = length(way);
        if (uMood.w > 0.5) return mix(color, deepWater(), 1.0 - exp(-far * 0.09));
        float amount = 1.0 - exp(-far * uFog.y);
        amount = max(amount, square(smoothstep(uFog.x * 0.45, uFog.x, far)));
        return mix(color, skyColor(normalize(vec3(way.x, max(way.y, 0.0) + far * 0.004, way.z))), amount);
    }
);

/* Whether something is above a place: x for this very place, y for everything around it. */
static const char SHELTER[] = GLSL(
    const vec2 around[8] = vec2[8](vec2(0.9, 0.2), vec2(-0.3, 1.1), vec2(-1.4, -0.4), vec2(0.5, -1.6),
                                   vec2(2.1, 1.2), vec2(-1.5, 1.9), vec2(-2.0, -1.8), vec2(1.9, -1.9));
    float openAbove(vec3 rel) {
        vec3 at = (uAbove * vec4(rel, 1.0)).xyz * 0.5 + 0.5;
        return texture(uAboveMap, vec4(at.xy, 0.0, at.z));
    }
    vec2 shelter(vec3 rel, vec3 face) {
        if (uTexel.w < 0.5) return vec2(1.0);
        vec2 edge = abs((uAbove * vec4(rel, 1.0)).xy);
        float outside = smoothstep(0.88, 0.98, max(edge.x, edge.y));
        if (outside >= 1.0) return vec2(1.0);
        vec3 here = rel + face * 0.3 + vec3(0.0, 0.3, 0.0);
        vec3 near = rel + vec3(face.x, 0.0, face.z) * 1.4 + vec3(0.0, 0.5, 0.0);
        float direct = 0.0;
        float wide = 0.0;
        for (int i = 0; i < 4; i++) direct += openAbove(here + vec3(around[i].x, 0.0, around[i].y) * 0.14);
        int count = uCounts.w > 1.5 ? 8 : 4;
        for (int i = 0; i < count; i++) wide += openAbove(near + vec3(around[i].x, 0.0, around[i].y) * 1.3);
        /* Below a whole building and not only below an awning, less light comes from the side. */
        if (direct == 0.0) wide *= 0.4 + 0.6 * openAbove(rel + vec3(0.0, 3.2, 0.0));
        return mix(vec2(direct * 0.25, wide / float(count)), vec2(1.0), outside);
    }
);

/* A triangle that covers the whole picture. It needs no vertices. */
static const char WHOLE[] = GLSL(
    out vec2 vAt;
    void main() {
        vec2 p = vec2(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0);
        vAt = p * 0.5 + 0.5;
        gl_Position = vec4(p, 1.0, 1.0);
    }
);

static const char CLOUDS[] = GLSL(
    vec4 clouds(vec3 dir) {
        if (dir.y < 0.01) return vec4(0.0);
        float high = 1.0 / (dir.y + 0.13);
        vec2 p = dir.xz * high * 0.17 + uDrift.xy;
        float blur = max(0.0, log2(0.05 * high * high));
        mat2 turn = mat2(0.8, 0.6, -0.6, 0.8);
        vec2 q = p;
        float sum = 0.0;
        float ahead = 0.0;
        float weight = 0.5;
        for (int i = 0; i < 5; i++) {
            sum += weight * textureLod(uNoise, q, blur + float(i)).g;
            ahead += weight * textureLod(uNoise, q + uLit.xz * 0.03, blur + float(i)).g;
            q = turn * q * 2.03 + vec2(0.17, 0.31);
            weight *= 0.5;
        }
        float start = mix(0.60, 0.26, uWeather.x);
        float thick = smoothstep(start, start + 0.24, sum);
        float heavy = clamp(uSky.w + uWeather.y * 0.6 + uWeather.z * 0.3, 0.0, 1.0);
        float bright = clamp((sum - ahead) * 5.0 + 0.55, 0.0, 1.0) * (1.0 - 0.45 * thick * heavy);
        vec3 shade = mix(uHorizon.rgb * 0.55 + uZenith.rgb * 0.25, uHorizon.rgb * 0.42, heavy);
        vec3 shine = uHorizon.rgb * 0.6 + uLitColor.rgb * 0.30 * (1.0 - 0.75 * heavy);
        vec3 color = mix(shade, shine, bright);
        color += uSunColor.rgb * pow(max(dot(dir, uSun.xyz), 0.0), 12.0) * (1.0 - thick * 0.8) * 0.5 * uSun.w;
        color += vec3(0.20, 0.24, 0.40) * uSky.z * (1.2 - bright);
        return vec4(color, thick * smoothstep(0.01, 0.17, dir.y) * mix(0.82, 1.0, uWeather.x));
    }
);

static const char SKY_FRAGMENT[] = GLSL(
    in vec2 vAt;
    out vec4 oColor;
    void main() {
        vec4 away = uInverse * vec4(vAt * 2.0 - 1.0, 1.0, 1.0);
        vec3 dir = normalize(away.xyz / away.w - uEye.xyz);
        vec3 color = skyColor(dir);
        float dark = smoothstep(0.35, 0.95, uSky.x) * smoothstep(0.0, 0.25, dir.y) * (1.0 - 0.9 * uWeather.x);
        if (dark > 0.0) {
            vec3 at = dir * 190.0;
            vec3 cell = floor(at);
            float id = hash(cell.xy + cell.z * 17.0);
            vec3 spot = vec3(hash(cell.yz + 3.0), hash(cell.zx + 7.0), hash(cell.xy + 11.0)) * 0.6 + 0.2;
            float size = length(at - cell - spot);
            float twinkle = 0.75 + 0.25 * sin(uMood.x * (2.0 + id * 40.0) + id * 900.0);
            float star = id > 0.93 ? (1.0 - smoothstep(0.0, 0.24, size)) * square((id - 0.93) / 0.07) : 0.0;
            color += mix(vec3(0.7, 0.8, 1.0), vec3(1.0, 0.85, 0.65), fract(id * 91.0)) * star * twinkle * dark * 1.6;
            float band = exp(-square(dot(dir, vec3(0.55, 0.58, -0.60)) * 4.0));
            color += vec3(0.010, 0.012, 0.022) * band * textureLod(uNoise, dir.xz * 0.7, 1.0).g * dark;
        }
        float clear = 1.0 - 0.85 * uWeather.x;
        float toward = dot(dir, uSun.xyz);
        color += uSunColor.rgb * (smoothstep(0.99955, 0.99975, toward) * 14.0 + pow(max(toward, 0.0), 900.0) * 1.6) *
                 uSun.w * clear;
        float moon = dot(dir, uMoon.xyz);
        if (moon > 0.99 && uMoon.w > 0.0) {
            vec3 right = normalize(cross(vec3(0.0, 1.0, 0.0), uMoon.xyz));
            vec2 at = vec2(dot(dir, right), dot(dir, cross(uMoon.xyz, right))) / 0.024;
            float across = dot(at, at);
            float disc = 1.0 - smoothstep(0.92, 1.0, across);
            float marks = 0.55 + 0.6 * textureLod(uNoise, at * 0.23 + 0.5, 0.0).g;
            float edge = sqrt(max(1.0 - across, 0.0));
            color = mix(color, vec3(0.95, 0.97, 1.0) * marks * (0.6 + 0.4 * edge), disc * uMoon.w * clear);
            color += vec3(0.05, 0.065, 0.10) * pow(moon, 700.0) * uMoon.w * clear;
        }
        vec4 cover = clouds(dir);
        color = mix(color, cover.rgb, cover.a);
        if (uMood.w > 0.5) color = deepWater() * (1.0 + 2.5 * max(dir.y, 0.0));
        oColor = vec4(min(color, vec3(40.0)), 1.0);
    }
);

/* Where a vertex of a mesh lies, moved by the wind. Shadows need the same places. */
static const char PLACE[] = GLSL(
    layout(location = 0) in vec4 aPlace;
    layout(location = 1) in vec4 aNormal;
    layout(location = 2) in uvec4 aKind;
    uniform vec4 uPlace;
    uniform vec2 uTurn;
    vec3 turned(vec3 v) { return vec3(v.x * uTurn.y + v.z * uTurn.x, v.y, v.z * uTurn.y - v.x * uTurn.x); }
    vec3 placed() {
        vec3 rel = turned(aPlace.xyz / 64.0) + uPlace.xyz;
        bool leaf = int(aKind.x) == LEAVES;
        if ((leaf || (int(aKind.z) & DETAIL) != 0) && (int(aKind.z) & NIGHT) == 0) {
            vec2 at = rel.xz + uCamera.xz;
            float phase = at.x * 0.42951 + at.y * 0.36816;
            float gust = sin(uMood.x * 1.9 + phase) * 0.65 + sin(uMood.x * 4.1 + phase * 2.0) * 0.35;
            rel.xz += vec2(gust, 0.6 * cos(uMood.x * 1.5 + phase)) * aNormal.w * uMood.y * (leaf ? 0.10 : 0.08);
        }
        return rel;
    }
);

static const char SHADOW_VERTEX[] = GLSL(
    uniform mat4 uInto;
    void main() { gl_Position = uInto * vec4(placed(), 1.0); }
);

static const char SHADOW_FRAGMENT[] = GLSL(
    void main() {}
);

static const char WORLD_VERTEX[] = GLSL(
    out vec3 vRel;
    out vec3 vNormal;
    out vec2 vAt;
    out vec2 vWindow;
    flat out ivec4 vKind;
    flat out float vRandom;
    void main() {
        vec3 rel = placed();
        vec3 local = aPlace.xyz / 64.0;
        int axis = int(aPlace.w);
        int material = int(aKind.x);
        float scale = material == GRASS || material == SOIL || material == SAND || material == SNOW ? 0.1875 :
                      material == ASPHALT || material == ROAD || material == SIDEWALK || material == CONCRETE ?
                      0.25 : 0.5;
        vRel = rel;
        vNormal = turned(aNormal.xyz);
        vAt = (axis == 1 ? local.xz : axis == 0 ? local.zy : local.xy) * scale;
        vWindow = vec2(float(int(aKind.w) & 1), float(int(aKind.w) >> 1 & 1));
        vKind = ivec4(material, int(aKind.y), int(aKind.z), axis);
        vRandom = aNormal.w;
        gl_ClipDistance[0] = uEye.w > 0.5 ? rel.y + uCamera.y + 0.06 : 1.0;
        gl_Position = uView * vec4(rel, 1.0);
    }
);

static const char SURFACE[] = GLSL(
    in vec3 vRel;
    in vec3 vNormal;
    in vec2 vAt;
    in vec2 vWindow;
    flat in ivec4 vKind;
    flat in float vRandom;
    out vec4 oColor;
    uniform vec4 uPlace;
    uniform vec2 uTurn;
    uniform sampler2DArray uAlbedo;
    uniform sampler2DArray uSurface;
    uniform sampler2DArrayShadow uShadows;
    uniform sampler2DArrayShadow uLamps;

    float shadowIn(int layer, vec3 at) {
        float size = 1.0 / float(textureSize(uShadows, 0).x);
        int side = int(uCounts.w);
        float sum = 0.0;
        for (int y = 0; y < side; y++) for (int x = 0; x < side; x++) {
            vec2 move = (vec2(float(x), float(y)) - 0.5 * float(side - 1)) * size;
            sum += texture(uShadows, vec4(at.xy + move, float(layer), at.z));
        }
        return sum / float(side * side);
    }
    /* How much light of the sun or the moon arrives. Near places have finer shadows. */
    float sunlight(vec3 rel, vec3 face) {
        int count = int(uCounts.y);
        float slope = 1.0 - max(dot(face, uLit.xyz), 0.0);
        for (int i = 0; i < count; i++) {
            vec3 from = rel + face * uTexel[i] * (0.6 + 1.8 * slope);
            vec3 at = (uCascade[i] * vec4(from, 1.0)).xyz;
            float edge = max(abs(at.x), abs(at.y));
            if (edge > 0.97) continue;
            float light = shadowIn(i, at * 0.5 + 0.5);
            float leave = smoothstep(0.82, 0.97, edge);
            if (leave <= 0.0) return light;
            if (i + 1 == count) return mix(light, 1.0, leave);
            from = rel + face * uTexel[i + 1] * (0.6 + 1.8 * slope);
            return mix(light, shadowIn(i + 1, (uCascade[i + 1] * vec4(from, 1.0)).xyz * 0.5 + 0.5), leave);
        }
        return 1.0;
    }
    float lamplight(int i, vec3 rel) {
        vec4 at = uLamp[i] * vec4(rel, 1.0);
        if (at.w < 0.05) return 1.0;
        vec3 p = at.xyz / at.w * 0.5 + 0.5;
        if (abs(p.x - 0.5) > 0.49 || abs(p.y - 0.5) > 0.49) return 1.0;
        float size = 0.75 / float(textureSize(uLamps, 0).x);
        float sum = 0.0;
        for (int k = 0; k < 4; k++)
            sum += texture(uLamps, vec4(p.xy + vec2(k & 1, k >> 1) * 2.0 * size - size, float(i), p.z - 0.0006));
        return sum * 0.25;
    }
    /* Light from one direction that a surface sends to the eye. */
    vec3 reflected(vec3 n, vec3 v, vec3 l, vec3 albedo, vec3 mirror, float rough) {
        float nl = dot(n, l);
        if (nl <= 0.0) return vec3(0.0);
        vec3 h = normalize(v + l);
        float nv = max(dot(n, v), 0.03);
        float nh = max(dot(n, h), 0.0);
        float a = max(rough * rough, 0.02);
        float a2 = a * a;
        float d = nh * nh * (a2 - 1.0) + 1.0;
        float k = square(rough + 1.0) * 0.125;
        float g = 0.25 / ((nv * (1.0 - k) + k) * (nl * (1.0 - k) + k));
        vec3 f = mirror + (1.0 - mirror) * pow(1.0 - max(dot(v, h), 0.0), 5.0);
        return (albedo * (1.0 - f) + min(f * (a2 / (d * d) * g), vec3(24.0))) * nl;
    }
);

static const char WORLD_ROOM[] = GLSL(
    /* Rings that raindrops leave on water. */
    vec2 rings(vec2 at, float amount) {
        vec2 cell = floor(at);
        vec2 from = fract(at) - 0.5;
        float age = fract(uMood.x * 1.3 + hash(cell + 40.0));
        float far = length(from) - age * 0.46;
        return from * sin(far * 60.0) * exp(-abs(far) * 26.0) * (1.0 - age) * amount;
    }

    /* What can be seen through a window: a box with a lamp, furniture and curtains. */
    vec3 room(vec2 at, vec3 ray, float random, bool shop) {
        float depth = shop ? 1.8 : 1.2 + 0.8 * fract(random * 7.7);
        ray.xy += vec2(lessThan(abs(ray.xy), vec2(1e-3))) * 1e-3;
        vec3 side = vec3(ray.x > 0.0 ? 1.0 : 0.0, ray.y > 0.0 ? 1.0 : 0.0, depth);
        vec3 way = (side - vec3(at, 0.0)) / ray;
        float near = min(way.x, min(way.y, way.z));
        vec3 p = vec3(at, 0.0) + ray * near;
        vec3 wall = mix(vec3(0.62, 0.45, 0.30), vec3(0.55, 0.57, 0.52), fract(random * 3.3));
        if (near == way.y) wall = ray.y > 0.0 ? vec3(0.75) : vec3(0.20, 0.12, 0.07);
        vec3 lamp = p - vec3(0.5, 0.96, depth * 0.5);
        float light = 0.25 + 0.95 / (1.0 + 4.0 * dot(lamp, lamp));
        if (near != way.y && shop) {
            /* Shelves full of goods, which become one color far away. */
            vec2 place = vec2((near == way.z ? p.x : p.z + 3.0) * 12.0, p.y * 7.0);
            vec2 item = fract(place);
            float kind = hash(floor(place * vec2(0.34, 1.0)) + floor(random * 50.0));
            vec3 goods = vec3(0.25, 0.20, 0.15) + vec3(0.12, 0.08, 0.06) * cos(6.283 * (kind + vec3(0.0, 0.25, 0.55)));
            float tall = 0.60 + 0.35 * hash(floor(place) + 7.0);
            if (item.x < 0.12 || item.y < 0.14 || item.y > tall) goods = vec3(0.10, 0.075, 0.055);
            float blur = smoothstep(0.1, 0.7, max(fwidth(at.x) * 12.0, fwidth(at.y) * 7.0));
            wall = p.y > 0.80 ? vec3(0.42, 0.39, 0.34) : mix(goods, vec3(0.19, 0.15, 0.11), blur);
        } else if (near == way.z) {
            float column = floor(p.x * 5.0);
            float top = 0.18 + 0.32 * hash(vec2(column, random * 91.0));
            if (p.y < top) wall *= 0.25 + 0.25 * hash(vec2(column + 9.0, random * 57.0));
        }
        float cloth = 0.10 + 0.22 * fract(random * 5.1);
        float fold = min(at.x, 1.0 - at.x);
        vec3 color = wall * light;
        if (!shop && fract(random * 13.1) > 0.35 && fold < cloth)
            color = mix(vec3(0.42, 0.30, 0.22), vec3(0.45, 0.42, 0.36), fract(random * 17.0)) *
                    (0.32 + 0.12 * sin(at.x * 90.0));
        vec3 warm = mix(vec3(1.0, 0.68, 0.36), vec3(1.0, 0.86, 0.66), fract(random * 11.0));
        if (shop) warm = vec3(1.0, 0.90, 0.76);
        else if (fract(random * 23.0) > 0.92)
            warm = vec3(0.45, 0.65, 1.0) * (0.8 + 0.2 * sin(uMood.x * 6.0 + random * 40.0));
        return color * warm;
    }

    /* The surroundings as they appear in shiny things. */
    vec3 surroundings(vec3 dir, float rough, float open) {
        vec3 color = skyColor(normalize(vec3(dir.x, max(dir.y, 0.02), dir.z)));
        vec3 dull = uAmbient.rgb;
        color = mix(color, dull, rough * 0.8);
        vec3 ground = dull * 0.32;
        color = mix(color, ground, (1.0 - smoothstep(-0.10 - 0.3 * rough, 0.06, dir.y)));
        return mix(vec3(0.16, 0.13, 0.10), color, open);
    }
);

static const char WORLD_MATERIAL[] = GLSL(
    struct Look { vec3 albedo; vec3 mirror; vec3 n; float rough; float puddle; float coat; };

    Look look(vec3 world, vec3 face, float far, float outside, bool glass) {
        Look s;
        int material = vKind.x;
        vec4 skin = texture(uAlbedo, vec3(vAt, float(material)));
        vec4 form = texture(uSurface, vec3(vAt, float(material)));
        s.albedo = pow(skin.rgb, vec3(2.2));
        float large = texture(uNoise, world.xz / 64.0).g;
        if (material == FLOWER) {
            int kind = clamp((vKind.y - 32) / 56, 0, 3);
            vec3 petals = kind == 0 ? vec3(0.89, 0.63, 0.12) : kind == 1 ? vec3(0.81, 0.27, 0.19) :
                          kind == 2 ? vec3(0.87, 0.79, 0.64) : vec3(0.49, 0.32, 0.68);
            s.albedo = petals * (0.8 + 0.4 * skin.a);
        } else s.albedo *= clamp(float(vKind.y) / 128.0, 0.45, 1.5);
        if (material == LEAVES) s.albedo = mix(vec3(brightness(s.albedo)), s.albedo, 0.86);
        /* Close to the eye, one more and much finer pattern. */
        if (far < 40.0 && !glass) {
            float fine = texture(uNoise, vAt * 3.0).a;
            float strength = material <= SIDEWALK || material == CONCRETE ? 0.45 : 0.2;
            if (material == GRASS) {
                fine = 0.5 * texture(uNoise, vAt * vec2(2.2, 0.7)).a + 0.5 * texture(uNoise, vAt.yx * vec2(2.3, 0.6)).a;
                strength = 1.7;
            }
            s.albedo *= 1.0 + (fine - 0.5) * strength * (1.0 - far / 40.0);
        }
        bool nature = material == GRASS || material == SOIL || material == SAND || material == SNOW ||
                      material == LEAVES || material == STONE;
        s.albedo *= 1.0 + (large - 0.5) * (nature ? 0.34 : 0.24);
        s.rough = form.b;
        float metal = form.a;
        bool car = uPlace.w > 0.5;
        s.coat = 0.0;
        if (car && !glass && material != DARK && (vKind.z & EMISSIVE) == 0) {
            s.coat = 1.0;
            s.rough = 0.34;
            metal = material == SILVER ? 0.85 : 0.35;
        }
        /* The slope of the pattern, along the directions of the texture. */
        vec3 across = vKind.w == 0 ? vec3(uTurn.x, 0.0, uTurn.y) : vec3(uTurn.y, 0.0, -uTurn.x);
        vec3 along = vKind.w == 1 ? vec3(uTurn.x, 0.0, uTurn.y) : vec3(0.0, 1.0, 0.0);
        bool road = material == ASPHALT || material == ROAD;
        float relief = car ? 0.06 : glass ? 0.05 : material == FLOOR ? 0.08 :
                       road || material >= SKIN_FIRST && material <= SKIN_LAST ? 0.12 : 0.30;
        vec2 bump = (form.rg * 2.0 - 1.0) * relief;
        s.n = normalize(face + across * bump.x + along * bump.y);
        if (material == POOL) {
            /* The basin of a fountain. Lakes and the sea have their own program. */
            vec4 a = texture(uNoise, world.xz * 0.21875 + uMood.x * vec2(0.05, 0.02));
            vec4 b = texture(uNoise, world.zx * 0.28125 - uMood.x * vec2(0.03, 0.04));
            s.n = normalize(face + vec3(a.g + b.b - 1.0, 0.0, a.b + b.g - 1.0) * 0.18);
            s.albedo *= 0.5;
            s.rough = 0.05;
        }
        s.puddle = 0.0;
        bool shines = (vKind.z & EMISSIVE) != 0;
        if (!glass && !shines && !car) {
            float wet = uWeather.w * outside * smoothstep(-0.2, 0.5, face.y);
            bool paved = road || material == SIDEWALK || material == CONCRETE || material == STONE;
            if (wet > 0.0) {
                if (paved && face.y > 0.8) {
                    float low = texture(uNoise, world.xz * 0.0546875).b * 0.6 +
                                texture(uNoise, world.xz * 0.171875).g * 0.4;
                    float limit = mix(0.12, 0.44, uWeather.w);
                    s.puddle = (1.0 - smoothstep(limit - 0.03, limit + 0.06, low)) * wet;
                }
                s.albedo *= mix(1.0, paved ? 0.52 : 0.72, wet);
                s.rough = mix(s.rough, paved ? 0.30 : 0.55, wet * 0.8);
            }
            float white = uWeather.z * outside * smoothstep(0.35, 0.80, s.n.y);
            white *= smoothstep(0.0, 0.35, uWeather.z * 1.25 - (1.0 - large) * 0.5);
            if (road) white *= 0.35 + 0.5 * smoothstep(0.42, 0.62, large);
            if (white > 0.0) {
                s.albedo = mix(s.albedo, vec3(0.74, 0.79, 0.87), white);
                s.rough = mix(s.rough, 0.6, white);
                s.n = normalize(mix(s.n, face, 0.6 * white));
                metal *= 1.0 - white;
            }
            if (s.puddle > 0.0) {
                s.rough = mix(s.rough, 0.04, s.puddle);
                s.n = normalize(mix(s.n, vec3(0.0, 1.0, 0.0), s.puddle * 0.95));
                if (uWeather.y > 0.05 && far < 50.0) {
                    vec2 ring = rings(world.xz * 2.0, uWeather.y * s.puddle * (1.0 - smoothstep(25.0, 50.0, far)));
                    s.n = normalize(s.n + vec3(ring.x, 0.0, ring.y) * 0.5);
                }
            }
        }
        if (glass) {
            s.rough = 0.05;
            metal = 0.0;
            if ((vKind.z & NIGHT) != 0) s.albedo *= 0.12; /* what is behind it counts */
        }
        s.mirror = mix(vec3(glass ? 0.10 : 0.04), s.albedo, metal);
        s.albedo *= 1.0 - metal;
        return s;
    }
);

/* The main program of a surface consists of the next two strings. */
static const char WORLD_LIGHT[] = GLSL(
    uniform sampler2D uSceneMap;
    void main() {
        int material = vKind.x;
        int flags = vKind.z;
        vec3 way = vRel - uEye.xyz;
        float far = length(way);
        bool preview = uPlace.w < -0.01;
        if ((flags & DETAIL) != 0 && !preview &&
            far > uFog.z * (0.7 + 0.3 * hash(gl_FragCoord.xy))) discard;
        vec3 v = -way / max(far, 1e-3);
        vec3 face = normalize(vNormal);
        vec3 world = vRel + uCamera.xyz;
        bool glass = material >= GLASS_FIRST && material <= GLASS_LAST;
        bool car = uPlace.w > 0.5;
        float night = uSky.x;
        vec2 open = shelter(vRel, face);
        if (car) open = max(open, vec2(0.8));
        Look s = look(world, face, far, open.x, glass);
        vec3 n = s.n;

        float shade = uLit.w > 0.0 ? sunlight(vRel, face) : 0.0;
        if (uWeather.x > 0.1 && shade > 0.0) {
            float over = texture(uNoise, world.xz / 256.0 + uDrift.xy * 0.5).g;
            shade *= 1.0 - 0.45 * uWeather.x * smoothstep(0.40, 0.66, over);
        }
        vec3 sun = uLitColor.rgb * shade;
        vec3 color = reflected(n, v, uLit.xyz, s.albedo, s.mirror, s.rough) * sun;
        if (s.coat > 0.0) color += reflected(face, v, uLit.xyz, vec3(0.0), vec3(0.05), 0.12) * sun;
        if (s.puddle > 0.0) color += reflected(n, v, uLit.xyz, vec3(0.0), vec3(0.03), 0.06) * sun * s.puddle;
        if (material == LEAVES || material == GRASS || material == FLOWER)
            color += s.albedo * sun * (0.10 + 0.55 * pow(max(-dot(v, uLit.xyz), 0.0), 3.0)) *
                     max(0.35 - 0.65 * dot(n, uLit.xyz), 0.0);

        int count = int(uCounts.x);
        int shaded = int(uCounts.z);
        for (int i = 0; i < count; i++) {
            vec3 to = uLight[i].place.xyz - vRel;
            float reach = uLight[i].place.w;
            float d2 = dot(to, to);
            if (d2 >= reach * reach) continue;
            float d = sqrt(d2);
            vec3 l = to / max(d, 1e-3);
            int kind = int(uLight[i].color.w);
            float fall = square(1.0 - square(d2 / (reach * reach))) / (1.0 + d2 * (kind == HEAD ? 0.02 : 0.09));
            if (kind == ROOM) fall *= 1.0 - open.y * (1.0 - night);
            else {
                float edge = uLight[i].cone.w;
                if (kind != TAIL)
                    fall *= smoothstep(edge, edge + (kind == HEAD ? 0.14 : 0.35), -dot(l, uLight[i].cone.xyz));
                else fall *= 0.35 + 0.65 * max(-dot(l, uLight[i].cone.xyz), 0.0);
            }
            if (fall <= 0.002) continue;
            if (i < shaded) fall *= lamplight(i, vRel + face * 0.05);
            color += reflected(n, v, l, s.albedo, s.mirror, max(s.rough, 0.08)) * uLight[i].color.rgb * fall;
            if (s.coat + s.puddle > 0.0)
                color += reflected(s.coat > 0.0 ? face : n, v, l, vec3(0.0), vec3(0.04), 0.1) *
                         uLight[i].color.rgb * fall;
        }

);

static const char WORLD_FINISH[] = GLSL(
        /* Light from everywhere: from the sky, or from the walls of a room. */
        vec3 below = uAmbient.rgb * 0.45;
        vec3 sky = mix(below, uAmbient.rgb, n.y * 0.5 + 0.5);
        vec3 inside = vec3(0.080, 0.070, 0.056) + vec3(0.10, 0.10, 0.105) * brightness(uAmbient.rgb);
        vec3 ambient = mix(inside, sky, open.y);
        color += s.albedo * ambient;

        float facing = max(dot(n, v), 0.0);
        vec3 seen = surroundings(reflect(-v, n), s.rough, max(open.y, glass ? 0.85 : 0.0));
        vec3 gloss = s.mirror + (max(vec3(1.0 - s.rough), s.mirror) - s.mirror) * pow(1.0 - facing, 5.0);
        if (glass) {
            vec3 inner = s.albedo * ambient * 0.35;
            if ((flags & NIGHT) != 0) {
                vec3 up = vec3(0.0, 1.0, 0.0);
                vec3 right = normalize(cross(face, up));
                /* The corners count along the axes of the mesh, whichever side is seen. */
                vec3 axis = vKind.w == 0 ? vec3(uTurn.x, 0.0, uTurn.y) : vec3(uTurn.y, 0.0, -uTurn.x);
                float side = dot(right, axis) > 0.0 ? 1.0 : -1.0;
                vec3 ray = vec3(-dot(v, right) * side, -v.y, max(dot(v, face), 0.12));
                bool shop = (flags & SHOP) != 0;
                float on = smoothstep(0.10 + 0.35 * fract(vRandom * 31.0), 0.30 + 0.45 * fract(vRandom * 31.0), night);
                if (shop) on = max(on, 0.45);
                vec3 lamps = vec3(0.10) * uAmbient.rgb + vec3(1.9) * on;
                vec2 frame = min(vWindow, 1.0 - vWindow);
                inner = room(vWindow, ray, vRandom, shop) * lamps * smoothstep(0.0, 0.025, min(frame.x, frame.y));
            }
            color = color * 0.6 + mix(inner, seen, gloss);
        } else {
            color += seen * gloss * mix(0.35, 1.0, open.y);
            if (s.coat > 0.0)
                color += surroundings(reflect(-v, face), 0.05, open.y) *
                         (0.04 + 0.6 * pow(1.0 - max(dot(face, v), 0.0), 5.0));
            if (s.puddle > 0.0)
                color = mix(color, surroundings(reflect(-v, n), 0.03, open.y),
                            s.puddle * (0.03 + 0.97 * pow(1.0 - facing, 5.0)));
        }

        if ((flags & EMISSIVE) != 0) {
            vec3 lens = pow(texture(uAlbedo, vec3(vAt, float(material))).rgb, vec3(2.2));
            float power = 3.2;
            if (material == LAMP_LENS)
                power = mix(car ? 1.6 : 0.8, 6.0, max(smoothstep(0.08, 0.4, night), 1.0 - open.y));
            else if (car) power = mix(0.9, 3.0, night);
            color = lens * power;
        }
        float depth = -(vRel.y + uCamera.y);
        if (depth > 0.0) {
            vec2 at = world.xz * 0.15625;
            float a = texture(uNoise, at + vec2(uMood.x * 0.03, 0.0)).b;
            float b = texture(uNoise, at * 1.4 - vec2(0.0, uMood.x * 0.026)).b;
            color += s.albedo * sun * pow(clamp(1.0 - abs(a - b) * 2.6, 0.0, 1.0), 4.0) * 1.2 * exp(-depth * 0.35);
        }
        if (preview) color += s.albedo * 0.22 * night;
        color = min(fogged(color, vRel), vec3(40.0));
        if (preview) color = mix(texture(uSceneMap, gl_FragCoord.xy * uScreen.xy).rgb, color, -uPlace.w);
        oColor = vec4(color, 1.0);
    }
);

static const char LANDSCAPE_VERTEX[] = GLSL(
    layout(location = 0) in vec4 aPlace;
    layout(location = 1) in vec4 aNormal;
    layout(location = 2) in uvec4 aKind;
    uniform vec4 uPlace;
    uniform sampler2D uLoadedMap;
    /* Everything that a loaded chunk shows in more detail is moved out of the picture. */
    bool replaced() {
        if (aKind.w == 0u) return false;
        ivec2 at = ivec2(uScreen.zw) + ivec2(int(aKind.y), int(aKind.w)) - 128;
        if (at.x < 0 || at.y < 0 || at.x >= LOADED || at.y >= LOADED) return false;
        return texelFetch(uLoadedMap, at, 0).r > 0.5;
    }
);

static const char LANDSCAPE_MAIN[] = GLSL(
    out vec3 vRel;
    out vec3 vNormal;
    out float vAcross;
    flat out ivec2 vKind;
    flat out float vRandom;
    void main() {
        vRel = aPlace.xyz / 16.0 + uPlace.xyz;
        vNormal = aNormal.xyz;
        vAcross = aPlace.w / 64.0;
        vKind = ivec2(int(aKind.x), int(aKind.z));
        vRandom = aNormal.w;
        gl_ClipDistance[0] = uEye.w > 0.5 ? vRel.y + uCamera.y + 0.06 : 1.0;
        gl_Position = replaced() ? vec4(0.0, 0.0, 2.0, 1.0) : uView * vec4(vRel, 1.0);
    }
);

static const char LANDSCAPE_FRAGMENT[] = GLSL(
    in vec3 vRel;
    in vec3 vNormal;
    in float vAcross;
    flat in ivec2 vKind;
    flat in float vRandom;
    out vec4 oColor;
    uniform sampler2DArray uAlbedo;
    /* The smallest version of a texture is the average color of its material. */
    vec3 average(int material) {
        return pow(textureLod(uAlbedo, vec3(0.5, 0.5, float(material)), 9.0).rgb, vec3(2.2));
    }
    void main() {
        vec3 n = normalize(vNormal);
        vec3 world = vRel + uCamera.xyz;
        vec3 way = vRel - uEye.xyz;
        vec3 v = -normalize(way);
        vec3 albedo = average(vKind.x);
        float large = texture(uNoise, world.xz / 64.0).g;
        float wide = texture(uNoise, world.xz / 512.0).g;
        float open = 1.0;
        float shine = 0.0;
        vec3 glow = vec3(0.0);
        float height = world.y - 8.0;
        if (vKind.y == SHOW_GROUND) {
            /* Streets, which are the same in every country. */
            vec2 place = mod(vRel.xz + uCity.xy + 0.5 * COUNTRY, vec2(COUNTRY)) - 0.5 * COUNTRY;
            vec2 street = abs(mod(place + 0.5 * BLOCK, vec2(BLOCK)) - 0.5 * BLOCK);
            float soft = max(fwidth(vRel.x), fwidth(vRel.z)) + 0.01;
            bool city = max(abs(place.x), abs(place.y)) < CITY_EDGE;
            float paved = city ? min(street.x, street.y) - ROAD_WIDTH : min(abs(place.x), abs(place.y)) - 4.0;
            paved = 1.0 - smoothstep(-soft, soft, paved);
            if (!city && vKind.x == SIDEWALK) albedo = average(GRASS);
            /* The flatter one looks over the land, the more of it is hidden behind trees. */
            float trees = vKind.x == GRASS ? 0.21 : vKind.x == SNOW ? 0.05 : 0.0;
            /* Turned by angles at which the pattern still repeats after 1024 m. */
            trees *= texture(uNoise, vec2(world.x + 2.0 * world.z, 2.0 * world.x - world.z) / 64.0).r +
                     texture(uNoise, vec2(3.0 * world.x + world.z, 3.0 * world.z - world.x) / 256.0).g;
            trees = (1.0 - exp(-trees * (0.6 + 1.0 / max(v.y, 0.01)))) * (city ? 0.2 : 1.0);
            albedo *= (0.83 + 0.34 * large) * (0.85 + 0.3 * wide);
            albedo = mix(albedo, average(LEAVES) * 0.8, trees);
            albedo = mix(albedo, average(ASPHALT), paved);
            n = normalize(n + vec3(large - 0.5, 0.0, wide - 0.5) * 0.5);
            if (vKind.x == SNOW || uWeather.z > 0.0)
                albedo = mix(albedo, vec3(0.74, 0.79, 0.87), uWeather.z * smoothstep(0.5, 0.85, n.y));
            albedo *= 1.0 - 0.35 * uWeather.w;
        } else if (vKind.y == SHOW_WINDOWS || vKind.y == SHOW_GLASS) {
            vec2 at = vec2(vAcross / 3.1, (height - 4.2) / 3.2);
            vec2 cell = floor(at);
            vec2 in01 = fract(at);
            vec2 soft = fwidth(at) + 0.02;
            vec2 side = smoothstep(vec2(0.17, 0.22) - soft, vec2(0.17, 0.22) + soft, in01) *
                        (1.0 - smoothstep(vec2(0.83, 0.80) - soft, vec2(0.83, 0.80) + soft, in01));
            float window = side.x * side.y;
            float pane = window;
            if (vKind.y == SHOW_GLASS) window = max(window, 0.75);
            if (height < 4.2) window = vKind.y == SHOW_GLASS ? 0.0 : 0.5;
            window *= (1.0 - smoothstep(0.5, 1.4, max(soft.x, soft.y))) * 0.6 + 0.4;
            float id = hash(cell + vRandom * 97.0 + floor(vNormal.xz * 2.0) * 31.0);
            albedo = mix(albedo, albedo * 0.18, window * (vKind.y == SHOW_GLASS ? 0.5 : 1.0));
            shine = window;
            /* Windows smaller than a pixel show the average of all, or they would flicker. */
            float tiny = smoothstep(0.35, 1.0, max(soft.x, soft.y));
            float on = mix(step(0.62, hash(cell + id * 50.0)), 0.38, tiny);
            on *= smoothstep(0.10 + 0.35 * id, 0.30 + 0.45 * id, uSky.x);
            glow = mix(vec3(1.0, 0.55, 0.22), vec3(1.0, 0.74, 0.46), fract(id * 13.0)) * 0.42;
            glow *= on * min(window, pane + 0.1);
        } else if (vKind.y == SHOW_BEACON) {
            float blink = 0.25 + 0.75 * step(0.5, fract(uMood.x * 0.5));
            glow = vec3(4.0, 0.15, 0.10) * smoothstep(0.1, 0.4, uSky.x) * blink;
        }
        float light = max(dot(n, uLit.xyz), 0.0);
        vec3 color = albedo * (uLitColor.rgb * light * (1.0 - 0.35 * uWeather.x) +
                               uAmbient.rgb * mix(0.45, 1.0, n.y * 0.5 + 0.5));
        if (shine > 0.0) {
            vec3 back = reflect(-v, n);
            vec3 seen = mix(skyColor(normalize(vec3(back.x, max(back.y, 0.02), back.z))), uAmbient.rgb * 0.32,
                            (1.0 - smoothstep(-0.1, 0.06, back.y)));
            color = mix(color, seen, shine * (0.10 + 0.9 * pow(1.0 - max(dot(n, v), 0.0), 5.0)));
        }
        oColor = vec4(fogged(color + glow, vRel), 1.0);
    }
);

static const char WATER_MAIN[] = GLSL(
    uniform vec2 uTurn; /* 1 for the distant sea, whose units are uPlace.w */
    out vec3 vRel;
    void main() {
        vRel = aPlace.xyz / uPlace.w + uPlace.xyz;
        gl_Position = uTurn.x > 0.5 && replaced() ? vec4(0.0, 0.0, 2.0, 1.0) : uView * vec4(vRel, 1.0);
    }
);

static const char WATER_FRAGMENT[] = GLSL(
    in vec3 vRel;
    out vec4 oColor;
    uniform sampler2D uMirrorMap;
    uniform sampler2D uSceneMap;
    uniform sampler2D uDepthMap;
    uniform float uA; /* 1 if there is a mirrored picture */
    uniform float uB; /* 1 if the picture without water is known */
    vec2 rings(vec2 at) {
        vec2 cell = floor(at);
        vec2 from = fract(at) - 0.5;
        float age = fract(uMood.x * 1.3 + hash(cell + 40.0));
        float far = length(from) - age * 0.46;
        return from * sin(far * 60.0) * exp(-abs(far) * 26.0) * (1.0 - age);
    }
    float waves(vec2 at) {
        float t = uMood.x;
        return texture(uNoise, at * 0.0546875 + vec2(t * 0.012, t * 0.007)).g * 0.55 +
               texture(uNoise, at * 0.140625 - vec2(t * 0.015, t * 0.023)).g * 0.30 +
               texture(uNoise, at * 0.390625 + vec2(t * 0.030, -t * 0.020)).r * 0.15;
    }
    void main() {
        float far = length(vRel);
        vec3 v = -vRel / far;
        vec2 at = vRel.xz + uCamera.xz;
        float rise = 1.6 + 1.4 * uMood.y;
        float h = waves(at);
        vec3 n = normalize(vec3((h - waves(at + vec2(0.22, 0.0))) * rise, 1.0,
                                (h - waves(at + vec2(0.0, 0.22))) * rise));
        n = normalize(mix(n, vec3(0.0, 1.0, 0.0), smoothstep(60.0, 500.0, far) * 0.85));
        if (uWeather.y > 0.05 && far < 60.0) {
            vec2 ring = rings(at * 1.5) * uWeather.y * (1.0 - smoothstep(30.0, 60.0, far));
            n = normalize(n + vec3(ring.x, 0.0, ring.y) * 0.6);
        }
        vec2 screen = gl_FragCoord.xy * uScreen.xy;
        if (v.y < 0.0) {
            /* From below, the surface shows the sky above only where it is steep enough. */
            float through = smoothstep(0.55, 0.80, -v.y + (h - 0.5) * 0.4);
            vec3 color = mix(deepWater() * 1.8, skyColor(vec3(0.0, 1.0, 0.0)) * 0.6, through);
            oColor = vec4(fogged(color, vRel), 0.92);
            return;
        }
        float depth = 6.0;
        vec3 under = deepWater();
        if (uB > 0.5) {
            vec4 back = uInverse * vec4(screen * 2.0 - 1.0, texture(uDepthMap, screen).r * 2.0 - 1.0, 1.0);
            depth = max(length(back.xyz / back.w) - far, 0.0);
            vec2 bent = clamp(screen + n.xz * min(depth * 0.02, 0.03), vec2(0.002), vec2(0.998));
            vec4 other = uInverse * vec4(bent * 2.0 - 1.0, texture(uDepthMap, bent).r * 2.0 - 1.0, 1.0);
            float bentDepth = length(other.xyz / other.w) - far;
            if (bentDepth > 0.0) depth = bentDepth;
            else bent = screen;
            vec3 pass = exp(-vec3(0.42, 0.13, 0.10) * depth);
            under = texture(uSceneMap, bent).rgb * pass + deepWater() * (1.0 - pass);
        }
        vec3 r = reflect(-v, n);
        r.y = abs(r.y);
        vec3 seen = skyColor(r);
        if (uA > 0.5) {
            vec4 clip = uMirror * vec4(vRel, 1.0);
            vec2 place = clip.xy / clip.w * 0.5 + 0.5 + n.xz * vec2(0.05, 0.09);
            seen = texture(uMirrorMap, clamp(place, vec2(0.002), vec2(0.998))).rgb;
        }
        float gloss = 0.02 + 0.98 * pow(1.0 - max(dot(n, v), 0.0), 5.0);
        vec3 color = mix(under, seen, gloss);
        float facing = max(dot(n, normalize(v + uLit.xyz)), 0.0);
        float glint = pow(facing, 420.0) * 9.0 + pow(facing, 40.0) * 0.12;
        color += uLitColor.rgb * glint * (1.0 - 0.85 * uWeather.x);
        float foam = texture(uNoise, at * 0.28125 + uMood.x * 0.02).g - 0.5;
        foam = 1.0 - smoothstep(0.05, 0.55, depth + foam * 0.7);
        color = mix(color, uAmbient.rgb * 0.8 + uLitColor.rgb * 0.15, foam * 0.55);
        oColor = vec4(fogged(color, vRel), clamp(smoothstep(0.0, 0.10, depth) + 0.15, 0.0, 1.0));
    }
);

/* Rain and snow: a box of drops that repeats around the camera. */
static const char PARTICLES_VERTEX[] = GLSL(
    uniform vec4 uPlace; /* right side of the camera; 1 for snow */
    out vec2 vAt;
    out float vStrength;
    float random(float v) { v = fract(v * 0.1031); v *= v + 33.33; return fract(v * (v + v)); }
    void main() {
        float id = float(gl_InstanceID);
        bool snow = uPlace.w > 0.5;
        vec3 a = vec3(random(id * 1.13 + 0.7), random(id * 2.71 + 3.1), random(id * 4.37 + 7.9));
        const vec3 box = vec3(32.0, 24.0, 32.0);
        float speed = snow ? 1.3 + a.z : 17.0 + a.z * 6.0;
        vec3 p = a * box;
        p.y -= uMood.x * speed;
        p.xz += uDrift.zw * (snow ? 0.5 : 1.0);
        if (snow) p.xz += vec2(sin(uMood.x * 1.1 + a.x * 25.0), cos(uMood.x * 0.9 + a.y * 22.0)) * 0.55;
        vec3 rel = mod(p - uCamera.xyz, box) - box * 0.5;
        float far = length(rel);
        vec2 corner = vec2(float(gl_VertexID & 1), float(gl_VertexID >> 1)) * 2.0 - 1.0;
        vec3 fall = normalize(vec3(uMood.y * 2.2, -speed, uMood.y * 1.4));
        vec3 up = snow ? cross(uPlace.xyz, normalize(rel)) : fall;
        vec3 side = snow ? uPlace.xyz : normalize(cross(fall, rel));
        float width = max(snow ? 0.016 + 0.016 * a.x : 0.0035, far * uScreen.y * 0.7);
        float size = snow ? width : 0.16 + 0.16 * a.y;
        vAt = corner;
        vStrength = smoothstep(0.4, 1.6, far) * (1.0 - smoothstep(9.0, 15.5, far)) *
                    (snow ? 0.9 * uWeather.z : 0.42 * uWeather.y * min(1.0, 0.0035 / width + 0.25));
        vec3 sky = (uAbove * vec4(rel, 1.0)).xyz * 0.5 + 0.5;
        bool roof = uTexel.w > 0.5 && texture(uAboveMap, vec4(sky.xy, 0.0, sky.z)) < 0.5;
        if (roof || rel.y + uCamera.y < 0.0) vStrength = 0.0;
        gl_Position = vStrength > 0.0 ? uView * vec4(rel + side * corner.x * width + up * corner.y * size, 1.0)
                                      : vec4(0.0, 0.0, 2.0, 1.0);
    }
);

static const char PARTICLES_FRAGMENT[] = GLSL(
    uniform vec4 uPlace;
    in vec2 vAt;
    in float vStrength;
    out vec4 oColor;
    void main() {
        float shape = uPlace.w > 0.5 ? (1.0 - smoothstep(0.3, 1.0, length(vAt)))
                                     : (1.0 - abs(vAt.x)) * (1.0 - smoothstep(0.3, 1.0, abs(vAt.y)));
        vec3 color = uAmbient.rgb * (uPlace.w > 0.5 ? 1.5 : 1.25) + uLitColor.rgb * 0.12 +
                     vec3(0.2, 0.24, 0.36) * uSky.z +
                     vec3(0.010, 0.012, 0.018);
        oColor = vec4(color, shape * vStrength);
    }
);

static const char LIGHTNING_VERTEX[] = GLSL(
    uniform vec4 uPlace; /* direction, form */
    out float vSide;
    float random(float v) { return fract(sin(v * 127.1 + uPlace.w * 311.7) * 43758.5453); }
    void main() {
        float down = float(gl_VertexID >> 1) / 24.0;
        vec3 right = vec3(-uPlace.z, 0.0, uPlace.x);
        float wide = uCamera.w * 0.72;
        float bend = (random(floor(down * 24.0 + 0.5)) - 0.5) * 0.045 + (random(floor(down * 6.0)) - 0.5) * 0.05;
        vSide = float(gl_VertexID & 1) * 2.0 - 1.0;
        vec3 p = vec3(uPlace.x, mix(0.52, -0.02, down), uPlace.z) +
                 right * (bend * down + vSide * 0.0022 * (1.3 - down));
        gl_Position = uView * vec4(p * wide, 1.0);
    }
);

static const char LIGHTNING_FRAGMENT[] = GLSL(
    in float vSide;
    out vec4 oColor;
    void main() { oColor = vec4(vec3(9.0, 11.0, 20.0) * uSky.z * (1.0 - abs(vSide)), 1.0); }
);

/* Corners and creases get less light from around them. */
static const char OCCLUSION[] = GLSL(
    in vec2 vAt;
    out vec4 oColor;
    uniform sampler2D uDepthMap;
    uniform float uA; /* number of samples */
    uniform float uB; /* pixels that one meter covers at a distance of one meter */
    vec3 place(vec2 at) {
        /* The place must belong to the very pixel whose depth is read. */
        vec2 size = vec2(textureSize(uDepthMap, 0));
        at = (clamp(floor(at * size), vec2(0.0), size - 1.0) + 0.5) / size;
        vec4 p = uInverse * vec4(at * 2.0 - 1.0, textureLod(uDepthMap, at, 0.0).r * 2.0 - 1.0, 1.0);
        return p.xyz / p.w;
    }
    vec3 slope(vec3 here, vec3 before, vec3 after) {
        return abs(dot(after - here, here)) < abs(dot(here - before, here)) ? after - here : here - before;
    }
    void main() {
        vec2 size = 1.0 / vec2(textureSize(uDepthMap, 0));
        vec2 at = vAt + 0.25 * size;
        vec3 here = place(at);
        float far = length(here);
        oColor = vec4(1.0, far / 256.0, 0.0, 1.0);
        if (far > 90.0) return;
        vec3 dx = slope(here, place(at - vec2(size.x, 0.0)), place(at + vec2(size.x, 0.0)));
        vec3 dy = slope(here, place(at - vec2(0.0, size.y)), place(at + vec2(0.0, size.y)));
        vec3 n = normalize(cross(dx, dy));
        float turn = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))) * 6.2831853;
        float reach = min(0.9 * uB / far, 90.0);
        float sum = 0.0;
        int count = int(uA);
        for (int i = 0; i < count; i++) {
            float t = (float(i) + 0.5) / float(count);
            float angle = t * 6.2831853 * 2.4 + turn;
            vec3 to = place(at + vec2(cos(angle), sin(angle)) * t * reach * size) - here;
            float d2 = dot(to, to);
            sum += max(dot(to, n) - 0.012 - 0.0015 * far, 0.0) / (d2 + 0.02) * (1.0 - smoothstep(0.3, 0.81, d2)) * 0.45;
        }
        float dark = min(1.8 * sum / float(count), 0.85) * (1.0 - smoothstep(50.0, 90.0, far));
        oColor.r = 1.0 - dark;
    }
);

static const char SMOOTH[] = GLSL(
    in vec2 vAt;
    out vec4 oColor;
    uniform sampler2D uPicture;
    void main() {
        vec2 size = 1.0 / vec2(textureSize(uPicture, 0));
        vec2 here = texture(uPicture, vAt).rg;
        float sum = 0.0;
        float weights = 0.0;
        for (int y = -2; y < 2; y++) for (int x = -2; x < 2; x++) {
            vec2 other = texture(uPicture, vAt + (vec2(float(x), float(y)) + 0.5) * size).rg;
            float weight = max(1.0 - abs(other.g - here.g) / (0.004 + here.g * 0.05), 0.001);
            sum += other.r * weight;
            weights += weight;
        }
        oColor = vec4(sum / weights, here.g, 0.0, 1.0);
    }
);

/* The glow around bright places: smaller and smaller pictures, added up again. */
static const char BRIGHT[] = GLSL(
    in vec2 vAt;
    out vec4 oColor;
    uniform sampler2D uSceneMap;
    void main() {
        vec2 size = 1.0 / vec2(textureSize(uSceneMap, 0));
        vec3 sum = vec3(0.0);
        float weights = 0.0;
        for (int i = 0; i < 4; i++) {
            vec2 corner = vec2(float(i & 1), float(i >> 1)) * 2.0 - 1.0;
            vec3 c = min(texture(uSceneMap, vAt + corner * size).rgb, vec3(30.0));
            float weight = 1.0 / (1.0 + brightness(c));
            sum += c * weight;
            weights += weight;
        }
        vec3 color = sum / weights;
        float most = max(color.r, max(color.g, color.b));
        oColor = vec4(color * smoothstep(1.6, 4.0, most), 1.0);
    }
);

static const char DOWN[] = GLSL(
    in vec2 vAt;
    out vec4 oColor;
    uniform sampler2D uPicture;
    void main() {
        vec2 size = 1.0 / vec2(textureSize(uPicture, 0));
        vec3 sum = texture(uPicture, vAt).rgb * 4.0;
        for (int i = 0; i < 4; i++)
            sum += texture(uPicture, vAt + (vec2(float(i & 1), float(i >> 1)) * 2.0 - 1.0) * size).rgb;
        oColor = vec4(sum / 8.0, 1.0);
    }
);

static const char UP[] = GLSL(
    in vec2 vAt;
    out vec4 oColor;
    uniform sampler2D uPicture;
    void main() {
        vec2 size = 1.0 / vec2(textureSize(uPicture, 0));
        vec3 sum = vec3(0.0);
        for (int i = 0; i < 4; i++) {
            vec2 corner = vec2(float(i & 1), float(i >> 1)) * 2.0 - 1.0;
            sum += texture(uPicture, vAt + corner * size * 0.5).rgb * 2.0;
            sum += texture(uPicture, vAt + vec2(corner.x + corner.y, corner.x - corner.y) * size * 0.5).rgb;
        }
        oColor = vec4(sum / 12.0, 1.0);
    }
);

/* From the brightness of the world to the colors of a screen. */
static const char TONE[] = GLSL(
    in vec2 vAt;
    out vec4 oColor;
    uniform sampler2D uSceneMap;
    uniform sampler2D uDepthMap;
    uniform sampler2D uGlow;
    uniform sampler2D uOcclusion;
    uniform vec4 uPlace; /* the sun in the picture, strength of its beams, 1 with occlusion */
    void main() {
        vec2 at = vAt;
        if (uMood.z > 0.05) {
            float where = smoothstep(0.30, 0.52, at.y) * (1.0 - smoothstep(0.56, 0.80, at.y));
            at.x += sin(at.y * 85.0 + uMood.x * 5.2) * 0.0012 * uMood.z * where;
        }
        if (uMood.w > 0.5) at += vec2(sin(at.y * 24.0 + uMood.x * 2.1), cos(at.x * 20.0 + uMood.x * 1.7)) * 0.0025;
        at = clamp(at, vec2(0.001), vec2(0.999));
        vec3 color = texture(uSceneMap, at).rgb;
        if (uPlace.w > 0.5) color *= texture(uOcclusion, at).r;
        color += texture(uGlow, at).rgb * (0.10 + 0.10 * uSky.x);
        if (uPlace.z > 0.01) {
            vec2 on = (uPlace.xy - at) / 24.0;
            vec2 p = at + on * hash(gl_FragCoord.xy);
            float beams = 0.0;
            float weight = 1.0;
            for (int i = 0; i < 24; i++) {
                if (textureLod(uDepthMap, clamp(p, vec2(0.0), vec2(1.0)), 0.0).r >= 1.0) beams += weight;
                p += on;
                weight *= 0.93;
            }
            color += uSunColor.rgb * beams * 0.011 * uPlace.z * (1.0 - smoothstep(0.1, 1.1, length(at - uPlace.xy)));
        }
        color *= uFog.w;
        /* Eyes see hardly any color in the dark. */
        float seen = brightness(color);
        color = mix(color, seen * vec3(0.82, 0.96, 1.25), 0.55 * uSky.x * (1.0 - smoothstep(0.0, 0.12, seen)));
        color = clamp(color * (2.51 * color + 0.03) / (color * (2.43 * color + 0.59) + 0.14), 0.0, 1.0);
        color = mix(vec3(brightness(color)), color, 1.10);
        color = mix(color, color * vec3(1.05, 0.99, 0.93), uSky.y * 0.35);
        vec2 middle = vAt * 2.0 - 1.0;
        color *= 1.0 - dot(middle, middle) * 0.07;
        color = pow(max(color, vec3(0.0)), vec3(1.0 / 2.2));
        oColor = vec4(color, brightness(color));
    }
);

/* Smooth the last jagged edges, scale to the window, and hide steps in slow gradients. */
static const char FINISH[] = GLSL(
    in vec2 vAt;
    out vec4 oColor;
    uniform sampler2D uPicture;
    void main() {
        vec2 size = 1.0 / vec2(textureSize(uPicture, 0));
        vec4 here = texture(uPicture, vAt);
        float nw = texture(uPicture, vAt + vec2(-0.5, 0.5) * size).a;
        float ne = texture(uPicture, vAt + vec2(0.5, 0.5) * size).a;
        float sw = texture(uPicture, vAt + vec2(-0.5, -0.5) * size).a;
        float se = texture(uPicture, vAt + vec2(0.5, -0.5) * size).a;
        float low = min(here.a, min(min(nw, ne), min(sw, se)));
        float high = max(here.a, max(max(nw, ne), max(sw, se)));
        vec3 color = here.rgb;
        if (high - low > max(0.03, high * 0.10)) {
            vec2 dir = vec2((sw + se) - (nw + ne), (nw + sw) - (ne + se));
            float least = min(abs(dir.x), abs(dir.y)) + max((nw + ne + sw + se) * 0.03125, 0.0078125);
            dir = clamp(dir / least, vec2(-6.0), vec2(6.0)) * size;
            vec4 a = 0.5 * (texture(uPicture, vAt - dir * 0.16667) + texture(uPicture, vAt + dir * 0.16667));
            vec4 b = a * 0.5 + 0.25 * (texture(uPicture, vAt - dir * 0.5) + texture(uPicture, vAt + dir * 0.5));
            color = b.a < low || b.a > high ? a.rgb : b.rgb;
        }
        color += (texelFetch(uNoise, ivec2(gl_FragCoord.xy) & 255, 0).a - 0.5) / 255.0;
        oColor = vec4(color, 1.0);
    }
);

static const char PICTURE_VERTEX[] = GLSL(
    out vec2 vAt;
    void main() {
        vec2 p = vec2(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0);
        vAt = vec2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);
        gl_Position = vec4(p, 0.0, 1.0);
    }
);

static const char PICTURE_FRAGMENT[] = GLSL(
    in vec2 vAt;
    out vec4 oColor;
    uniform sampler2D uPicture;
    void main() { oColor = texture(uPicture, vAt); }
);

/* Behind the menu: a city at dusk, reflected in the water in front of it. */
static const char MENU[] = GLSL(
    in vec2 vAt;
    out vec4 oColor;
    uniform float uA; /* time */
    uniform float uB; /* width of the picture relative to its height */
    float random(float v) { return fract(sin(v * 127.1) * 43758.5453); }
    float random(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
    const float shore = 0.22;
    vec3 city(vec2 at) {
        float up = clamp((at.y - shore) / (1.0 - shore), 0.0, 1.0);
        vec3 color = mix(vec3(0.95, 0.54, 0.28), vec3(0.24, 0.24, 0.44), smoothstep(0.0, 0.42, up));
        color = mix(color, vec3(0.05, 0.09, 0.22), smoothstep(0.32, 0.96, up));
        float sun = length((at - vec2(0.72, shore + 0.07)) * vec2(uB, 1.0));
        color += vec3(1.0, 0.68, 0.34) * exp(-sun * 4.5) * 0.65;
        color += vec3(1.4, 0.95, 0.58) * (1.0 - smoothstep(0.036, 0.040, sun));
        vec2 grid = at * vec2(62.0 * uB, 62.0);
        float star = random(floor(grid));
        if (star > 0.975) {
            float twinkle = 0.6 + 0.4 * sin(uA * (2.0 + star * 5.0) + star * 50.0);
            color += vec3(0.85, 0.92, 1.0) * (1.0 - smoothstep(0.02, 0.10, length(fract(grid) - 0.5))) * twinkle *
                     smoothstep(0.38, 0.78, up);
        }
        for (int i = 0; i < 4; i++) {
            float k = float(i);
            float line = (at.y - shore - 0.20 - k * 0.13) * 14.0;
            float shift = (at.x * (0.4 + k * 0.08) + uA * (0.006 + k * 0.002)) * 18.8 + k * 2.7;
            float band = exp(-line * line) * (0.5 + 0.5 * sin(shift));
            color = mix(color, mix(vec3(0.95, 0.64, 0.42), vec3(0.45, 0.38, 0.58), k * 0.25), band * 0.22);
        }
        for (int i = 0; i < 2; i++) {
            float k = float(i);
            float across = at.x * (i == 0 ? 14.6 : 10.1) * uB + k * 0.4;
            float house = floor(across);
            float from = fract(across);
            float top = shore + (i == 0 ? 0.14 : 0.05) + random(house + k * 97.0) * (i == 0 ? 0.28 : 0.22);
            if (at.y < top && from > 0.05 && from < 0.95) {
                color = mix(i == 0 ? vec3(0.11, 0.15, 0.25) : vec3(0.055, 0.075, 0.13), vec3(0.28, 0.22, 0.32),
                            smoothstep(shore, top, at.y) * 0.22);
                vec2 windows = vec2((from - 0.05) / 0.9 * 7.0, (at.y - shore) * (i == 0 ? 60.0 : 44.0));
                vec2 w = abs(fract(windows) - 0.5);
                float lit = random(floor(windows) + vec2(house * 13.0, k * 71.0));
                if (lit > (i == 0 ? 0.66 : 0.56) && w.x < 0.28 && w.y < 0.24)
                    color = mix(color, mix(vec3(1.0, 0.78, 0.42), vec3(0.68, 0.85, 1.0), fract(lit * 9.3)),
                                i == 0 ? 0.65 : 0.92);
            }
            if (i == 0 && random(house + 13.0) > 0.68) {
                float beacon = length(vec2((from - 0.5) / 14.6, at.y - top - 0.008));
                color += vec3(1.2, 0.15, 0.12) * exp(-beacon * 190.0) * (0.55 + 0.45 * sin(uA * 2.5 + house));
            }
        }
        float road = (at.y - shore) * 95.0;
        float right = fract(at.x * 1.6 - uA * 0.12) - 0.5;
        float left = fract(at.x * 1.3 + uA * 0.09 + 0.3) - 0.5;
        return color + exp(-road * road) * (vec3(1.2, 0.95, 0.65) * exp(-right * right * 900.0) +
                                            vec3(1.1, 0.2, 0.15) * exp(-left * left * 700.0));
    }
    void main() {
        vec3 color;
        if (vAt.y >= shore) color = city(vAt);
        else {
            float under = shore - vAt.y;
            float wave = sin(vAt.y * 220.0 + uA * 2.8) * 0.004 + sin(vAt.x * 45.0 - uA * 1.7) * 0.002;
            color = city(vec2(vAt.x + wave * (0.3 + under * 6.0), shore + under * 1.15)) * vec3(0.55, 0.58, 0.68);
            color += vec3(0.06, 0.05, 0.07) * under / shore;
        }
        color += (random(gl_FragCoord.xy) - 0.5) / 255.0;
        oColor = vec4(pow(clamp(color, 0.0, 1.0), vec3(1.0 / 1.5)), 1.0);
    }
);

#define PROGRAM(field) #field, offsetof(ClGL, program.field)
static const struct {
    const char *name;
    size_t place;              /* in ClGL */
    const char *vertex[PARTS], *fragment[PARTS];
    const char *into;          /* a third number or matrix that only this program has */
} sources[] = {
    {PROGRAM(sky), {WHOLE}, {SKY_COLOR, CLOUDS, SKY_FRAGMENT}, NULL},
    {PROGRAM(world), {PLACE, WORLD_VERTEX},
     {SKY_COLOR, SHELTER, SURFACE, WORLD_ROOM, WORLD_MATERIAL, WORLD_LIGHT, WORLD_FINISH}, NULL},
    {PROGRAM(shadow), {PLACE, SHADOW_VERTEX}, {SHADOW_FRAGMENT}, "uInto"},
    {PROGRAM(landscape), {LANDSCAPE_VERTEX, LANDSCAPE_MAIN}, {SKY_COLOR, LANDSCAPE_FRAGMENT}, NULL},
    {PROGRAM(water), {LANDSCAPE_VERTEX, WATER_MAIN}, {SKY_COLOR, WATER_FRAGMENT}, NULL},
    {PROGRAM(particles), {PARTICLES_VERTEX}, {PARTICLES_FRAGMENT}, NULL},
    {PROGRAM(lightning), {LIGHTNING_VERTEX}, {LIGHTNING_FRAGMENT}, NULL},
    {PROGRAM(occlusion), {WHOLE}, {OCCLUSION}, NULL},
    {PROGRAM(smooth), {WHOLE}, {SMOOTH}, NULL},
    {PROGRAM(bright), {WHOLE}, {BRIGHT}, NULL},
    {PROGRAM(down), {WHOLE}, {DOWN}, NULL},
    {PROGRAM(up), {WHOLE}, {UP}, NULL},
    {PROGRAM(tone), {WHOLE}, {TONE}, NULL},
    {PROGRAM(finish), {WHOLE}, {FINISH}, NULL},
    {PROGRAM(menu), {WHOLE}, {MENU}, NULL},
    {PROGRAM(picture), {PICTURE_VERTEX}, {PICTURE_FRAGMENT}, NULL}
};

static const struct { const char *name; int unit; } units[] = {
    {"uAlbedo", GL_UNIT_ALBEDO}, {"uSurface", GL_UNIT_SURFACE}, {"uNoise", GL_UNIT_NOISE},
    {"uShadows", GL_UNIT_SHADOWS}, {"uLamps", GL_UNIT_LAMPS}, {"uAboveMap", GL_UNIT_ABOVE},
    {"uLoadedMap", GL_UNIT_LOADED}, {"uMirrorMap", GL_UNIT_MIRROR}, {"uSceneMap", GL_UNIT_SCENE},
    {"uDepthMap", GL_UNIT_DEPTH}, {"uPicture", GL_UNIT_PICTURE}, {"uGlow", GL_UNIT_GLOW},
    {"uOcclusion", GL_UNIT_OCCLUSION}
};

static GLuint compile(const OgGL *gl, GLenum stage, const char *name, const char *head, const char *const *parts) {
    const char *text[PARTS + 2] = {head, SHARED};
    int count = 2;
    for (int i = 0; i < PARTS && parts[i]; i++) text[count++] = parts[i];
    GLuint shader = gl->glCreateShader(stage);
    if (!shader) return 0;
    gl->glShaderSource(shader, count, text, NULL);
    gl->glCompileShader(shader);
    GLint ok = 0;
    gl->glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok) return shader;
    char log[1024] = "";
    gl->glGetShaderInfoLog(shader, sizeof(log), NULL, log);
    fprintf(stderr, "The %s program for %s could not be compiled:\n%s\n",
            stage == GL_VERTEX_SHADER ? "vertex" : "fragment", name, log);
    gl->glDeleteShader(shader);
    return 0;
}

static bool link(const OgGL *gl, GlProgram *p, const char *name, const char *into, GLuint vertex, GLuint fragment) {
    p->id = gl->glCreateProgram();
    if (!p->id) return false;
    gl->glAttachShader(p->id, vertex);
    gl->glAttachShader(p->id, fragment);
    gl->glLinkProgram(p->id);
    GLint ok = 0;
    gl->glGetProgramiv(p->id, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024] = "";
        gl->glGetProgramInfoLog(p->id, sizeof(log), NULL, log);
        fprintf(stderr, "The program for %s could not be linked:\n%s\n", name, log);
        return false;
    }
    GLuint block = gl->glGetUniformBlockIndex(p->id, "Frame");
    if (block != GL_INVALID_INDEX) gl->glUniformBlockBinding(p->id, block, 0);
    gl->glUseProgram(p->id);
    for (size_t i = 0; i < OG_ARRAY_LEN(units); i++) {
        GLint at = gl->glGetUniformLocation(p->id, units[i].name);
        if (at >= 0) gl->glUniform1i(at, units[i].unit);
    }
    p->place = gl->glGetUniformLocation(p->id, "uPlace");
    p->turn = gl->glGetUniformLocation(p->id, "uTurn");
    p->a = gl->glGetUniformLocation(p->id, into ? into : "uA");
    p->b = gl->glGetUniformLocation(p->id, "uB");
    return true;
}

bool og_gl_build_programs(ClGL *g) {
    const OgGL *gl = &g->gl;
    char head[2048] = "#version 330 core\n";
    size_t used = strlen(head);
    for (size_t i = 0; i < OG_ARRAY_LEN(numbers); i++) {
        int n = snprintf(head + used, sizeof(head) - used, "#define %s %d\n", numbers[i].name, numbers[i].value);
        if (n < 0 || (size_t)n >= sizeof(head) - used) return false;
        used += (size_t)n;
    }
    for (size_t i = 0; i < OG_ARRAY_LEN(sources); i++) {
        GLuint vertex = compile(gl, GL_VERTEX_SHADER, sources[i].name, head, sources[i].vertex);
        GLuint fragment = compile(gl, GL_FRAGMENT_SHADER, sources[i].name, head, sources[i].fragment);
        bool ok = vertex && fragment &&
                  link(gl, (GlProgram *)((char *)g + sources[i].place), sources[i].name, sources[i].into,
                       vertex, fragment);
        if (vertex) gl->glDeleteShader(vertex);
        if (fragment) gl->glDeleteShader(fragment);
        if (!ok) { og_gl_free_programs(g); return false; }
    }
    return true;
}

void og_gl_free_programs(ClGL *g) {
    for (size_t i = 0; i < OG_ARRAY_LEN(sources); i++) {
        GlProgram *p = (GlProgram *)((char *)g + sources[i].place);
        if (p->id) g->gl.glDeleteProgram(p->id);
        memset(p, 0, sizeof(*p));
    }
}
