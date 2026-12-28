#include "city_render.h"

const uint8_t *cl_font_glyph(unsigned c);

#define TAU 6.28318530718f

typedef struct { float x, y, z; } V;
typedef struct {
    ClMesh *m;
    float x, y, z;
    float c, s;
} Build;

static Build build_at(ClMesh *m, float x, float y, float z, float yaw) {
    Build b = {m, x, y, z, cosf(yaw), sinf(yaw)};
    return b;
}

static V vec(float x, float y, float z) { return (V){x, y, z}; }

static void arr(V v, float out[3]) { out[0] = v.x; out[1] = v.y; out[2] = v.z; }

static V transform(const Build *b, V p) {
    return vec(b->x + b->c * p.x + b->s * p.z, b->y + p.y,
               b->z - b->s * p.x + b->c * p.z);
}

static void face(const Build *b, V a, V c, V d, V e, V n, uint8_t mat, uint8_t tint, uint8_t flags) {
    float p[4][3], normal[3];
    arr(transform(b, a), p[0]); arr(transform(b, c), p[1]);
    arr(transform(b, d), p[2]); arr(transform(b, e), p[3]);
    normal[0] = b->c * n.x + b->s * n.z;
    normal[1] = n.y;
    normal[2] = -b->s * n.x + b->c * n.z;
    cl_mesh_quad(b->m, p[0], p[1], p[2], p[3], normal, mat, tint, flags);
}

/* Faces: +x, -x, +y, -y, +z, -z. */
static void boxf(const Build *b, float x0, float y0, float z0, float x1, float y1, float z1,
                 uint8_t mat, uint8_t tint, unsigned mask, uint8_t flags) {
    if (mask & 1) face(b, vec(x1,y0,z0), vec(x1,y1,z0), vec(x1,y1,z1), vec(x1,y0,z1), vec(1,0,0), mat,tint,flags);
    if (mask & 2) face(b, vec(x0,y0,z0), vec(x0,y1,z0), vec(x0,y1,z1), vec(x0,y0,z1), vec(-1,0,0), mat,tint,flags);
    if (mask & 4) face(b, vec(x0,y1,z0), vec(x1,y1,z0), vec(x1,y1,z1), vec(x0,y1,z1), vec(0,1,0), mat,tint,flags);
    if (mask & 8) face(b, vec(x0,y0,z0), vec(x1,y0,z0), vec(x1,y0,z1), vec(x0,y0,z1), vec(0,-1,0), mat,tint,flags);
    if (mask & 16) face(b, vec(x0,y0,z1), vec(x1,y0,z1), vec(x1,y1,z1), vec(x0,y1,z1), vec(0,0,1), mat,tint,flags);
    if (mask & 32) face(b, vec(x0,y0,z0), vec(x1,y0,z0), vec(x1,y1,z0), vec(x0,y1,z0), vec(0,0,-1), mat,tint,flags);
}

static void bx(const Build *b, float x0, float y0, float z0, float x1, float y1, float z1, uint8_t mat) {
    boxf(b, x0, y0, z0, x1, y1, z1, mat, 128, 55, 0);
}

static V sub(V a, V b) { return vec(a.x-b.x, a.y-b.y, a.z-b.z); }
static V cross(V a, V b) { return vec(a.y*b.z-a.z*b.y, a.z*b.x-a.x*b.z, a.x*b.y-a.y*b.x); }
static V norm(V a) {
    float l = sqrtf(a.x*a.x + a.y*a.y + a.z*a.z);
    return l > 1e-8f ? vec(a.x/l, a.y/l, a.z/l) : vec(0,1,0);
}
static V add(V a, V b) { return vec(a.x+b.x, a.y+b.y, a.z+b.z); }
static V mul(V a, float s) { return vec(a.x*s, a.y*s, a.z*s); }

static void tube(const Build *b, V a, V c, float ra, float rc, int sides, uint8_t mat, uint8_t tint) {
    V axis = norm(sub(c, a));
    V ref = fabsf(axis.y) < .9f ? vec(0,1,0) : vec(1,0,0);
    V u = norm(cross(axis, ref)), v = cross(axis, u);
    for (int i = 0; i < sides; i++) {
        float t0 = TAU * (float)i / (float)sides, t1 = TAU * (float)(i+1) / (float)sides;
        V n0 = add(mul(u, cosf(t0)), mul(v, sinf(t0)));
        V n1 = add(mul(u, cosf(t1)), mul(v, sinf(t1)));
        face(b, add(a,mul(n0,ra)), add(a,mul(n1,ra)), add(c,mul(n1,rc)), add(c,mul(n0,rc)),
             add(n0,n1), mat, tint, 0);
    }
}

static void ellipsoid(const Build *b, V center, V r, int sides, int rings, uint8_t mat, uint8_t tint) {
    for (int j = 0; j < rings; j++) {
        float p0 = 3.14159265f * (float)j / (float)rings;
        float p1 = 3.14159265f * (float)(j+1) / (float)rings;
        for (int i = 0; i < sides; i++) {
            float t0 = TAU * (float)i / (float)sides, t1 = TAU * (float)(i+1) / (float)sides;
            V n[4] = {
                vec(sinf(p0)*cosf(t0), cosf(p0), sinf(p0)*sinf(t0)),
                vec(sinf(p0)*cosf(t1), cosf(p0), sinf(p0)*sinf(t1)),
                vec(sinf(p1)*cosf(t1), cosf(p1), sinf(p1)*sinf(t1)),
                vec(sinf(p1)*cosf(t0), cosf(p1), sinf(p1)*sinf(t0))
            };
            V p[4];
            for (int k = 0; k < 4; k++)
                p[k] = vec(center.x+n[k].x*r.x, center.y+n[k].y*r.y, center.z+n[k].z*r.z);
            V nn = add(add(n[0],n[1]),add(n[2],n[3]));
            face(b,p[0],p[1],p[2],p[3],nn,mat,tint,0);
        }
    }
}

static void flat(const Build *b, float x0, float z0, float x1, float z1, float y, uint8_t mat) {
    if (x1 <= x0 || z1 <= z0) return;
    face(b, vec(x0,y,z0), vec(x1,y,z0), vec(x1,y,z1), vec(x0,y,z1), vec(0,1,0), mat,128,0);
}

typedef struct {
    Build b;
    double x0, z0;
} Ground;

static void ground(Ground *g, double x0, double z0, double x1, double z1, float y, uint8_t mat) {
    x0 = OG_MAX(x0, g->x0); z0 = OG_MAX(z0, g->z0);
    x1 = OG_MIN(x1, g->x0 + 16); z1 = OG_MIN(z1, g->z0 + 16);
    if (x1-x0 < .001 || z1-z0 < .001) return;
    flat(&g->b, (float)(x0-g->x0), (float)(z0-g->z0), (float)(x1-g->x0), (float)(z1-g->z0), y, mat);
}

static int add_cut(double *cuts, int n, double value, double lo, double hi) {
    if (value <= lo || value >= hi || n >= 63) return n;
    for (int i = 0; i < n; i++) if (fabs(cuts[i]-value) < .0001) return n;
    int i = n;
    while (i > 0 && cuts[i-1] > value) { cuts[i] = cuts[i-1]; i--; }
    cuts[i] = value;
    return n+1;
}

static int cuts_for(double lo, double *cuts) {
    int n = 2;
    cuts[0] = lo; cuts[1] = lo+16;
    int first = (int)floor(lo/80)-1, last = (int)floor((lo+16)/80)+1;
    static const double offsets[] = {-14,-10,0,10,14,38,42};
    for (int k = first; k <= last; k++)
        for (size_t j = 0; j < OG_ARRAY_LEN(offsets); j++)
            n = add_cut(cuts,n,k*80.0+offsets[j],lo,lo+16);
    double center = og_city_center_axis(lo);
    n = add_cut(cuts,n,center-334,lo,lo+16);
    n = add_cut(cuts,n,center+334,lo,lo+16);
    return n;
}

/* Markings are expressed along a road. axis 0: road runs along z;
 * axis 1: road runs along x. */
static void mark(Ground *g, int axis, double center, double across0, double across1,
                 double along0, double along1, uint8_t mat) {
    if (axis == 0) ground(g,center+across0,along0,center+across1,along1,.025f,mat);
    else ground(g,along0,center+across0,along1,center+across1,.025f,mat);
}

void cl_city_ground(ClMesh *m, const OgWorld *w, const OgTerrain *t) {
    Ground g;
    g.x0 = (double)t->cx*16; g.z0 = (double)t->cz*16;
    g.b = build_at(m,0,OG_CITY_GROUND,0,0);
    double xs[64], zs[64];
    int nx = cuts_for(g.x0,xs), nz = cuts_for(g.z0,zs);
    for (int i = 0; i+1 < nx; i++) {
        for (int j = 0; j+1 < nz; j++) {
            double x = (xs[i]+xs[i+1])*.5, z = (zs[j]+zs[j+1])*.5;
            if (!og_city_contains(x,z)) continue;
            double rx = fabs(og_city_road_offset(x)), rz = fabs(og_city_road_offset(z));
            uint8_t mat = CL_SIDEWALK;
            float y = 0;
            if (rx < 10 || rz < 10) mat = CL_ASPHALT;
            else if (rx < 14 || rz < 14) { mat = CL_SIDEWALK; y = .04f; }
            else {
                int32_t cx = (int32_t)floor(x/80), cz = (int32_t)floor(z/80);
                if (og_city_park(w->seed,cx,cz)) {
                    double lx = og_city_local(x), lz = og_city_local(z);
                    mat = (lx >= 38 && lx <= 42) || (lz >= 38 && lz <= 42) ? CL_CREAM : OG_MAT_GRASS;
                } else mat = CL_CONCRETE;
                y = .04f;
            }
            ground(&g,xs[i],zs[j],xs[i+1],zs[j+1],y,mat);
        }
    }

    /* Curbs and road markings for every road segment touching this chunk. */
    for (int axis = 0; axis < 2; axis++) {
        double across = axis == 0 ? g.x0 : g.z0;
        double along = axis == 0 ? g.z0 : g.x0;
        int r0 = (int)floor((across-16)/80), r1 = (int)ceil((across+32)/80);
        for (int r = r0; r <= r1; r++) {
            int lr = r - og_city_origin(r);
            if (lr < OG_CITY_MIN || lr > OG_CITY_MAX) continue;
            double c = r*80.0;
            if (c+14 < across || c-14 > across+16) continue;
            int s0 = (int)floor(along/80)-1, s1 = (int)floor((along+16)/80);
            for (int s = s0; s <= s1; s++) {
                double a = s*80.0;
                int ls = s - og_city_origin(s);
                if (ls >= OG_CITY_MIN && ls <= OG_CITY_MAX) {
                    for (int side = -1; side <= 1; side += 2) {
                        double center = side*.12;
                        mark(&g,axis,c,center-.055,center+.055,a+14,a+66,CL_YELLOW);
                        mark(&g,axis,c,side*7.35-.06,side*7.35+.06,a+14,a+66,CL_WHITE);
                        for (double d = 16; d < 65; d += 6)
                            mark(&g,axis,c,side*3.7-.08,side*3.7+.08,a+d,OG_MIN(a+d+3,a+66),CL_WHITE);
                        /* Parking bay dividers. */
                        for (double d = 17; d <= 65; d += 6) {
                            double p0 = side < 0 ? -10 : 7.4, p1 = side < 0 ? -7.4 : 10;
                            mark(&g,axis,c,p0,p1,a+d,a+d+.1,CL_WHITE);
                        }
                        double curb = c + side*10;
                        double lo = OG_MAX(a+10,along), hi = OG_MIN(a+70,along+16);
                        if (hi > lo && curb >= across && curb <= across+16) {
                            float q = (float)(curb-across), l0=(float)(lo-along), l1=(float)(hi-along);
                            if (axis == 0)
                                face(&g.b,vec(q,0,l0),vec(q,.04f,l0),vec(q,.04f,l1),vec(q,0,l1),
                                     vec((float)-side,0,0),CL_CONCRETE,128,0);
                            else
                                face(&g.b,vec(l0,0,q),vec(l0,.04f,q),vec(l1,.04f,q),vec(l1,0,q),
                                     vec(0,0,(float)-side),CL_CONCRETE,128,0);
                        }
                    }
                }
                /* Crosswalks around each intersection. */
                if (ls >= OG_CITY_MIN && ls <= OG_CITY_MAX+1) {
                    for (int side = -1; side <= 1; side += 2) {
                        double p0 = side < 0 ? a-13.5 : a+10.6;
                        double p1 = side < 0 ? a-10.6 : a+13.5;
                        double mid = (p0+p1)*.5;
                        double wx = axis == 0 ? c : mid, wz = axis == 0 ? mid : c;
                        if (!og_city_contains(wx,wz)) continue;
                        for (double k = -9.3; k < 9.4; k += 1.35)
                            mark(&g,axis,c,k,k+.72,p0,p1,CL_WHITE);
                    }
                    /* Stop lines on the approaching right-hand side. */
                    if (axis == 0) {
                        mark(&g,axis,c,-7.4,0,a-14.2,a-13.85,CL_WHITE);
                        mark(&g,axis,c,0,7.4,a+13.85,a+14.2,CL_WHITE);
                    } else {
                        mark(&g,axis,c,-7.4,0,a+13.85,a+14.2,CL_WHITE);
                        mark(&g,axis,c,0,7.4,a-14.2,a-13.85,CL_WHITE);
                    }
                }
            }
        }
    }

    /* Country avenues continue beyond the city. */
    for (int axis = 0; axis < 2; axis++) {
        double across = axis == 0 ? g.x0 : g.z0;
        double along = axis == 0 ? g.z0 : g.x0;
        double c = og_city_center_axis(across+8);
        if (across > c+4.5 || across+16 < c-4.5) continue;
        for (int k = 0; k < 16; k++) {
            double p = along+k;
            double wx = axis == 0 ? c : p+.5, wz = axis == 0 ? p+.5 : c;
            if (og_city_contains(wx,wz)) continue;
            mark(&g,axis,c,-4,4,p,p+1,CL_ASPHALT);
            if (((int)floor(p) % 6 + 6) % 6 < 3) {
                if (axis == 0) ground(&g,c-.08,p,c+.08,p+1,.045f,CL_YELLOW);
                else ground(&g,p,c-.08,p+1,c+.08,.045f,CL_YELLOW);
            }
        }
    }

    OgSite site;
    if (og_site_near(g.x0+8,g.z0+8,12,&site)) {
        double h = site.half;
        static const uint8_t floors[OG_SITE_COUNT] = {OG_MAT_SOIL, OG_MAT_STONE, CL_CONCRETE, OG_MAT_GRASS, CL_CONCRETE};
        ground(&g,site.x-h,site.z-h,site.x+h,site.z+h,.03f,floors[site.kind]);
        if (site.kind == OG_SITE_FARM) {
            for (double r = -h+2; r < h-2; r += 3)
                ground(&g,site.x-h+2,site.z+r,site.x+h-2,site.z+r+1.2,.06f,CL_GREEN);
        } else if (site.kind == OG_SITE_STADIUM) {
            double fx = 32, fz = 20;
            ground(&g,site.x-fx,site.z-fz,site.x+fx,site.z-fz+.3,.06f,CL_WHITE);
            ground(&g,site.x-fx,site.z+fz-.3,site.x+fx,site.z+fz,.06f,CL_WHITE);
            ground(&g,site.x-fx,site.z-fz,site.x-fx+.3,site.z+fz,.06f,CL_WHITE);
            ground(&g,site.x+fx-.3,site.z-fz,site.x+fx,site.z+fz,.06f,CL_WHITE);
            ground(&g,site.x-.15,site.z-fz,site.x+.15,site.z+fz,.06f,CL_WHITE);
        }
    }
}

/* Text on a facade. The viewer's right is local -x when looking toward +z. */
static void sign_text(const Build *b, const char *text, float cx, float top, float z,
                      float max_width, float pixel, uint8_t mat) {
    size_t len = strlen(text);
    if (!len) return;
    float width = (float)(len*6-1)*pixel;
    if (width > max_width) { pixel *= max_width/width; width = max_width; }
    float left = cx + width*.5f;
    for (size_t i = 0; i < len; i++) {
        unsigned ch = (unsigned char)text[i];
        if (ch >= 'a' && ch <= 'z') ch -= 'a'-'A';
        const uint8_t *g = cl_font_glyph(ch);
        for (int row = 0; row < 7; row++) {
            int col = 0;
            while (col < 5) {
                if (!(g[row] & (1u << (4-col)))) { col++; continue; }
                int end = col+1;
                while (end < 5 && (g[row] & (1u << (4-end)))) end++;
                float x0 = left - (float)(i*6+(size_t)col)*pixel;
                float x1 = left - (float)(i*6+(size_t)end)*pixel;
                float y1 = top-(float)row*pixel, y0=y1-pixel;
                face(b,vec(x0,y0,z),vec(x1,y0,z),vec(x1,y1,z),vec(x0,y1,z),vec(0,0,-1),mat,128,0);
                col = end;
            }
        }
    }
}

/* A facade frame: local x runs across the facade, local z points inward. */
static Build facade(const Build *b, int side, float width, float depth) {
    Build f = *b;
    V origin;
    float yaw;
    switch (side) {
    case 0: origin=vec(0,0,0); yaw=0; break;
    case 1: origin=vec(width*.5f,0,depth*.5f); yaw=-1.5707963f; break;
    case 2: origin=vec(0,0,depth); yaw=3.14159265f; break;
    default: origin=vec(-width*.5f,0,depth*.5f); yaw=1.5707963f; break;
    }
    V p = transform(b,origin);
    float c=cosf(yaw), s=sinf(yaw);
    f.x=p.x; f.y=p.y; f.z=p.z;
    f.c=b->c*c-b->s*s;
    f.s=b->s*c+b->c*s;
    return f;
}

static void panel(const Build *f, float x0, float y0, float x1, float y1, float out,
                  uint8_t mat, uint8_t tint, uint8_t flags) {
    face(f,vec(x0,y0,-out),vec(x1,y0,-out),vec(x1,y1,-out),vec(x0,y1,-out),
         vec(0,0,-1),mat,tint,flags);
}

static uint8_t accent(const OgBuilding *b) {
    static const uint8_t colors[] = {CL_TEAL,CL_RED,CL_BLUE,CL_GREEN,CL_ORANGE,CL_PURPLE};
    if (b->type == OG_BLD_CAFE) return (b->hash & 1) ? CL_TEAL : CL_BROWN;
    if (b->type == OG_BLD_RESTAURANT) return (b->hash & 1) ? CL_RED : CL_ORANGE;
    return colors[(b->hash >> 4)%6];
}

static void table(const Build *b, float x, float z, uint8_t chair) {
    tube(b,vec(x,0,z),vec(x,.72f,z),.07f,.07f,6,CL_DARK,128);
    tube(b,vec(x,.72f,z),vec(x,.79f,z),.78f,.78f,10,CL_FLOOR,128);
    /* Round tabletop cap. */
    for (int i=0;i<10;i++) {
        float a=TAU*(float)i/10, c=TAU*(float)(i+1)/10;
        face(b,vec(x,.79f,z),vec(x+.78f*cosf(a),.79f,z+.78f*sinf(a)),
             vec(x+.78f*cosf(c),.79f,z+.78f*sinf(c)),vec(x,.79f,z),vec(0,1,0),CL_FLOOR,140,0);
    }
    for (int s=-1;s<=1;s+=2) {
        float cx=x+(float)s*1.15f;
        bx(b,cx-.23f,.43f,z-.23f,cx+.23f,.49f,z+.23f,chair);
        bx(b,cx+(float)s*.19f-.04f,.49f,z-.23f,cx+(float)s*.19f+.04f,.98f,z+.23f,chair);
        tube(b,vec(cx,0,z),vec(cx,.43f,z),.05f,.05f,4,CL_DARK,128);
    }
}

static void plant(const Build *b, float x, float z) {
    tube(b,vec(x,0,z),vec(x,.55f,z),.3f,.4f,8,CL_TERRACOTTA,128);
    ellipsoid(b,vec(x,1.05f,z),vec(.48f,.7f,.48f),7,4,OG_MAT_LEAVES,128);
}

static void interior(const Build *b, const OgBuilding *d) {
    float w=d->width*.5f, depth=d->depth;
    flat(b,-w+.3f,.3f,w-.3f,depth-.3f,.055f,d->type==OG_BLD_SHOP?CL_CREAM:CL_FLOOR);
    uint8_t wall=d->type==OG_BLD_APARTMENT?CL_CREAM:CL_WHITE;
    /* Split long interior walls to keep near-camera clipping stable. */
    int sections=(int)ceilf(depth/4.0f);
    for (int i=0;i<sections;i++) {
        float z0=.3f+(depth-.6f)*(float)i/(float)sections;
        float z1=.3f+(depth-.6f)*(float)(i+1)/(float)sections;
        face(b,vec(-w+.33f,0,z0),vec(-w+.33f,4,z0),vec(-w+.33f,4,z1),vec(-w+.33f,0,z1),vec(1,0,0),wall,128,0);
        face(b,vec(w-.33f,0,z0),vec(w-.33f,4,z0),vec(w-.33f,4,z1),vec(w-.33f,0,z1),vec(-1,0,0),wall,128,0);
    }
    face(b,vec(-w+.3f,0,depth-.33f),vec(w-.3f,0,depth-.33f),vec(w-.3f,4,depth-.33f),vec(-w+.3f,4,depth-.33f),vec(0,0,-1),wall,128,0);
    face(b,vec(-w,4,0),vec(w,4,0),vec(w,4,depth),vec(-w,4,depth),vec(0,-1,0),CL_WHITE,128,0);
    for (int s=-1;s<=1;s+=2) {
        float x0=s<0?-w:.0f;
        (void)x0;
        float a=s<0?-w+.3f:1.6f, c=s<0?-1.6f:w-.3f;
        face(b,vec(a,.1f,.3f),vec(c,.1f,.3f),vec(c,3.9f,.3f),vec(a,3.9f,.3f),vec(0,0,1),CL_GLASS_DARK,128,0);
    }
    uint8_t ac=accent(d);
    if (og_city_business(d)) {
        bx(b,-3.5f,0,7.6f,3.5f,1.02f,8.4f,ac);
        boxf(b,-3.6f,1.02f,7.5f,3.6f,1.1f,8.5f,CL_CREAM,128,63,0);
        bx(b,-3.5f,0,10.4f,3.5f,2.2f,11,CL_BROWN);
        for (int k=0;k<7;k++) {
            float x=-3.1f+(float)k*.95f;
            bx(b,x,1.25f,10.25f,x+.35f,1.65f,10.4f,k%2?CL_WHITE:CL_ORANGE);
            bx(b,x,.75f,10.25f,x+.35f,1.05f,10.4f,k%2?CL_TEAL:CL_RED);
        }
        bx(b,1.8f,1.1f,7.8f,2.4f,1.5f,8.2f,CL_DARK);
        bx(b,-2.2f,1.1f,7.8f,-1.4f,1.55f,8.2f,CL_SILVER);
    } else {
        for (int s=-1;s<=1;s+=2) {
            float x0=s<0?-7.5f:4.5f, x1=s<0?-4.5f:7.5f;
            bx(b,x0,0,5,x1,.48f,6,CL_TEAL);
            bx(b,x0,.48f,5.7f,x1,.95f,6,CL_TEAL);
        }
        bx(b,-1.5f,0,depth-1.0f,1.5f,2.8f,depth-.3f,CL_SILVER);
        panel(b,-.03f,0,.03f,2.8f,-depth+1.01f,CL_DARK,128,0);
    }
    for (int s=-1;s<=1;s+=2) {
        for (int row=0;row<2;row++) {
            float x=(float)s*6.8f, z=3.5f+(float)row*5.5f;
            if (d->type==OG_BLD_SHOP) {
                bx(b,x-.55f,0,z-1.6f,x+.55f,1.8f,z+1.6f,CL_SILVER);
                for (int level=0;level<3;level++)
                    for (int k=0;k<4;k++) {
                        static const uint8_t goods[]={CL_RED,CL_YELLOW,CL_GREEN,CL_ORANGE,CL_BLUE};
                        float zz=z-1.45f+(float)k*.75f, yy=.2f+(float)level*.55f;
                        bx(b,x-.62f,yy,zz,x+.62f,yy+.32f,zz+.48f,goods[(k+level+row)%5]);
                    }
            } else if (d->type!=OG_BLD_APARTMENT || row==1) table(b,x,z,ac);
        }
    }
    bx(b,-w+.3f,0,depth-1.2f,-w+3,1,depth-.3f,CL_BROWN);
    bx(b,w-3,0,depth-1.2f,w-.3f,1,depth-.3f,CL_BROWN);
    plant(b,-w+1.1f,depth-2.0f);
    plant(b,w-1.1f,depth-2.0f);
    for (int i=0;i<3;i++) {
        float z=3.0f+(float)i*6.0f;
        for (int s=-1;s<=1;s+=2)
            face(b,vec((float)s*4-1,3.97f,z-.3f),vec((float)s*4+1,3.97f,z-.3f),
                 vec((float)s*4+1,3.97f,z+.3f),vec((float)s*4-1,3.97f,z+.3f),
                 vec(0,-1,0),CL_LAMP,128,CL_TRI_EMISSIVE);
    }
    /* Wall art in the rear half of the room. */
    for (int s=-1;s<=1;s+=2) {
        float x=(float)s*(w-.32f);
        face(b,vec(x,1.5f,13),vec(x,1.5f,16),vec(x,3.1f,16),vec(x,3.1f,13),
             vec((float)-s,0,0),ac,128,0);
    }
}

static void building(const Build *b, const OgBuilding *d, bool low) {
    float w=d->width*.5f, depth=d->depth, h=d->height;
    static const uint8_t walls[]={CL_CREAM,CL_TERRACOTTA,CL_CONCRETE,CL_BROWN,CL_WHITE,CL_RED};
    uint8_t wall=walls[(d->hash>>36)%6];
    int country=og_country_at(d->x,d->z);
    static const uint8_t regional[OG_COUNTRIES][3]={
        {CL_CREAM,CL_TERRACOTTA,CL_CONCRETE},{CL_BROWN,CL_CONCRETE,CL_DARK},{CL_WHITE,CL_RED,CL_CREAM},
        {CL_ORANGE,CL_CREAM,CL_TERRACOTTA},{CL_GREEN,CL_BROWN,CL_CREAM},{CL_CONCRETE,CL_RED,CL_BROWN},
        {CL_TEAL,CL_WHITE,CL_BLUE},{CL_TERRACOTTA,CL_BROWN,CL_ORANGE},{CL_WHITE,CL_YELLOW,CL_CREAM}
    };
    if (country) wall=regional[country][(d->hash>>36)%3];
    uint8_t ac=accent(d);
    uint8_t glass=(d->hash>>40)%3==0?CL_GLASS_TEAL:(d->hash>>40)%3==1?CL_GLASS_BLUE:CL_GLASS_DARK;

    if (d->type==OG_BLD_OFFICE) {
        /* Podium and a slightly recessed glass tower. */
        bx(b,-w,0,0,w,4.2f,depth,CL_CONCRETE);
        float inset=1.0f;
        float upper=h;
        bool setback=d->floors>=12;
        if (setback) upper=4.2f+(float)(d->floors-4)*3.2f;
        bx(b,-w+inset,4.2f,inset,w-inset,upper,depth-inset,glass);
        if (setback) {
            bx(b,-w+inset-.2f,upper,inset-.2f,w-inset+.2f,upper+.35f,depth-inset+.2f,CL_SILVER);
            bx(b,-w+3.5f,upper+.35f,3.5f,w-3.5f,h,depth-3.5f,glass);
        }
    } else if (!d->enterable) {
        bx(b,-w,0,0,w,h,depth,wall);
    } else {
    /* Ground-floor walls, with an open doorway. */
        bx(b,-w,0,0,-w+.3f,4,depth,wall);
        bx(b,w-.3f,0,0,w,4,depth,wall);
        bx(b,-w,0,depth-.3f,w,4,depth,wall);
        bx(b,-w,0,0,-1.6f,4,.3f,wall);
        bx(b,1.6f,0,0,w,4,.3f,wall);
        boxf(b,-1.6f,2.9f,0,1.6f,4,.3f,wall,128,63,0);
        boxf(b,-w,4,0,w,h,depth,wall,128,55,0);
        interior(b,d);
    }

    for (int side=0;side<4;side++) {
        Build f=facade(b,side,d->width,depth);
        float fw=(side%2)?depth:d->width;
        float half=fw*.5f;
        if (d->type==OG_BLD_OFFICE) {
            /* Recessed tower: render facade details on its actual surface. */
            Build tower=f;
            tower.x += f.s*1.0f;
            tower.z += f.c*1.0f;
            float th=half-1.0f;
            int topfloor=d->floors>=12?d->floors-3:d->floors;
            for (int fl=1;fl<d->floors;fl++) {
                float y=4.2f+(float)(fl-1)*3.2f;
                Build q=tower;
                float hh=th;
                if (fl>=topfloor) {
                    q=f; q.x+=f.s*3.5f; q.z+=f.c*3.5f; hh=half-3.5f;
                }
                panel(&q,-hh,y,hh,y+.16f,.035f,CL_SILVER,128,0);
                int count=(int)(hh*2/3.0f);
                for (int k=0;k<count;k++) {
                    float x0=-hh+(float)k*(2*hh)/(float)count;
                    float x1=-hh+(float)(k+1)*(2*hh)/(float)count;
                    uint64_t r=og_mix64(d->hash+(uint64_t)(fl*97+k*13+side*31));
                    if (r%5==0)
                        panel(&q,x0+.08f,y+.22f,x1-.08f,y+3.05f,.025f,CL_GLASS_LIT,128,CL_TRI_NIGHT);
                    else if (r%5==1)
                        panel(&q,x0+.08f,y+.22f,x1-.08f,y+3.05f,.025f,CL_GLASS_BLUE,145,0);
                }
            }
            int count=(int)(th*2/3.0f);
            float upper=d->floors>=12?4.2f+(float)(d->floors-4)*3.2f:h;
            for (int k=0;k<=count;k++) {
                float x=-th+(float)k*(2*th)/(float)count;
                panel(&tower,x-.055f,4.2f,x+.055f,upper,.055f,CL_METAL,128,0);
            }
        } else {
            int count=OG_MAX(2,(int)((fw-1.5f)/3.2f));
            float spacing=(fw-1.2f)/(float)count;
            for (int fl=1;fl<d->floors;fl++) {
                float y=4.2f+(float)(fl-1)*3.2f;
                panel(&f,-half,y-.12f,half,y+.06f,.045f,CL_CREAM,118,0);
                for (int k=0;k<count;k++) {
                    float x=-half+.6f+((float)k+.5f)*spacing;
                    uint64_t r=og_mix64(d->hash+(uint64_t)(fl*97+k*13+side*31));
                    float ww=OG_MIN(1.05f,spacing*.34f);
                    panel(&f,x-ww-.12f,y+.65f,x+ww+.12f,y+2.65f,.035f,CL_CREAM,145,0);
                    bool lit=r%4==0;
                    panel(&f,x-ww,y+.77f,x+ww,y+2.53f,.055f,lit?CL_GLASS_LIT:CL_GLASS_DARK,
                          (uint8_t)(112+r%35),lit?CL_TRI_NIGHT:0);
                    if (!low) {
                        panel(&f,x-.035f,y+.77f,x+.035f,y+2.53f,.07f,CL_CONCRETE,128,CL_TRI_DETAIL);
                        boxf(&f,x-ww-.2f,y+.57f,-.22f,x+ww+.2f,y+.68f,0,CL_CONCRETE,128,55,CL_TRI_DETAIL);
                    }
                    if (d->type==OG_BLD_APARTMENT && side==0 && (k%2==0)) {
                        bx(&f,x-1.35f,y+.05f,-1.15f,x+1.35f,y+.2f,0,CL_CONCRETE);
                        bx(&f,x-1.35f,y+.2f,-1.15f,x+1.35f,y+1.05f,-1.05f,CL_METAL);
                        bx(&f,x-1.35f,y+.2f,-1.05f,x-1.27f,y+1.05f,0,CL_METAL);
                        bx(&f,x+1.27f,y+.2f,-1.05f,x+1.35f,y+1.05f,0,CL_METAL);
                    }
                }
            }
        }

        /* Ground-floor frontage. */
        if (side==0) {
            for (int s=-1;s<=1;s+=2) {
                float a=s<0?-half+.65f:2.0f, c=s<0?-2.0f:half-.65f;
                int count=OG_MAX(1,(int)((c-a)/3.0f));
                for (int k=0;k<count;k++) {
                    float x0=a+(c-a)*(float)k/(float)count;
                    float x1=a+(c-a)*(float)(k+1)/(float)count;
                    panel(&f,x0,.25f,x1,2.95f,.035f,CL_DARK,128,0);
                    panel(&f,x0+.12f,.4f,x1-.12f,2.82f,.055f,
                          og_city_business(d)?CL_GLASS_LIT:glass,128,
                          og_city_business(d)?CL_TRI_NIGHT:0);
                    /* A lighter upper pane gives daytime storefronts a reflective look. */
                    panel(&f,x0+.12f,1.85f,x1-.12f,2.82f,.065f,CL_GLASS_BLUE,135,0);
                    if (og_city_business(d)) {
                        /* Display goods behind the storefront glass. */
                        panel(&f,x0+.12f,.4f,x1-.12f,.85f,.07f,ac,128,0);
                    }
                }
            }
            if (d->enterable) {
                bx(&f,-1.78f,0,-.12f,-1.6f,3.05f,.3f,CL_DARK);
                bx(&f,1.6f,0,-.12f,1.78f,3.05f,.3f,CL_DARK);
                bx(&f,-1.78f,2.9f,-.12f,1.78f,3.08f,.3f,CL_DARK);
                /* Open glass doors folded inward. */
                boxf(&f,-1.58f,.05f,.3f,-1.48f,2.85f,.85f,CL_GLASS_TEAL,128,3,0);
                boxf(&f,1.48f,.05f,.3f,1.58f,2.85f,.85f,CL_GLASS_TEAL,128,3,0);
            } else {
                panel(&f,-1.5f,0,1.5f,2.9f,.06f,CL_DARK,128,0);
                panel(&f,-1.35f,.08f,-.06f,2.75f,.08f,CL_GLASS_BLUE,128,0);
                panel(&f,.06f,.08f,1.35f,2.75f,.08f,CL_GLASS_BLUE,128,0);
            }
            float sw=OG_MIN(half-.5f,7.5f);
            bx(&f,-sw,3.15f,-.28f,sw,4.12f,0,ac);
            sign_text(&f,d->name,0,3.99f,-.31f,sw*2-.5f,.105f,CL_WHITE);
            if (og_city_business(d)) {
                int stripes=12;
                float aw=half-.4f;
                for (int k=0;k<stripes;k++) {
                    float x0=-aw+2*aw*(float)k/(float)stripes;
                    float x1=-aw+2*aw*(float)(k+1)/(float)stripes;
                    uint8_t mat=(k%2)?CL_CREAM:ac;
                    face(&f,vec(x0,3.12f,-.1f),vec(x1,3.12f,-.1f),
                         vec(x1,2.78f,-1.65f),vec(x0,2.78f,-1.65f),vec(0,1,-.2f),mat,128,CL_TRI_DOUBLE);
                    face(&f,vec(x0,2.52f,-1.65f),vec(x1,2.52f,-1.65f),
                         vec(x1,2.78f,-1.65f),vec(x0,2.78f,-1.65f),vec(0,0,-1),mat,128,CL_TRI_DOUBLE);
                }
            } else {
                bx(&f,-2.5f,3.0f,-1.5f,2.5f,3.15f,0,CL_DARK);
            }
        } else {
            int count=(int)(fw/4.0f);
            for (int k=0;k<count;k++) {
                float x=-half+((float)k+.5f)*fw/(float)count;
                panel(&f,x-1.25f,.65f,x+1.25f,2.9f,.04f,CL_GLASS_DARK,128,0);
            }
        }
    }

    /* Roof parapets and mechanical equipment. */
    if (d->type!=OG_BLD_OFFICE) {
        face(b,vec(-w,h+.015f,0),vec(w,h+.015f,0),vec(w,h+.015f,depth),vec(-w,h+.015f,depth),
             vec(0,1,0),CL_METAL,110,0);
        bx(b,-w-.15f,h-.25f,-.15f,w+.15f,h+.15f,.25f,CL_CREAM);
        bx(b,-w-.15f,h-.25f,depth-.25f,w+.15f,h+.15f,depth+.15f,CL_CREAM);
        bx(b,-w-.15f,h-.25f,0,-w+.25f,h+.15f,depth,CL_CREAM);
        bx(b,w-.25f,h-.25f,0,w+.15f,h+.15f,depth,CL_CREAM);
        bx(b,-w,h,0,w,h+.65f,.2f,wall);
        bx(b,-w,h,depth-.2f,w,h+.65f,depth,wall);
        bx(b,-w,h,0,-w+.2f,h+.65f,depth,wall);
        bx(b,w-.2f,h,0,w,h+.65f,depth,wall);
    }
    float roof=h;
    if (country && d->type!=OG_BLD_OFFICE && !low) {
        /* Regional roof styles. */
        if (country%3==1) {
            for (int s=0;s<4;s++) {
                float in=(float)(s+1)*1.2f;
                if (in>=w || in*2>=depth) break;
                bx(b,-w+in,roof+(float)s*.8f,in,w-in,roof+(float)(s+1)*.8f,depth-in,country==4?CL_GREEN:CL_TERRACOTTA);
            }
            return;
        }
        if (country%3==2) {
            ellipsoid(b,vec(0,roof,depth*.5f),vec(OG_MIN(w,depth*.5f)*.7f,3,OG_MIN(w,depth*.5f)*.7f),10,4,
                      country==8?CL_YELLOW:CL_TEAL,128);
            return;
        }
    }
    bx(b,-3,roof,depth*.5f-2,0,roof+1.5f,depth*.5f+1,CL_SILVER);
    bx(b,2,roof,depth*.5f+1,4.5f,roof+1.1f,depth*.5f+3,CL_CONCRETE);
    if (d->type==OG_BLD_APARTMENT && (d->hash&2)) {
        tube(b,vec(3,roof,5),vec(3,roof+3,5),1.5f,1.5f,10,CL_BROWN,128);
        ellipsoid(b,vec(3,roof+3,5),vec(1.5f,.45f,1.5f),10,3,CL_DARK,128);
    }
    if (d->type==OG_BLD_OFFICE)
        tube(b,vec(0,roof,depth*.5f),vec(0,roof+7,depth*.5f),.12f,.04f,6,CL_SILVER,128);
}

void cl_build_tree(ClMesh *m, const ClAssets *assets, float x, float y, float z, uint8_t variant) {
    Build b=build_at(m,x,y,z,0);
    float scale=.9f+(float)(variant%7)*.045f;
    tube(&b,vec(0,0,0),vec(0,3.4f*scale,0),.23f,.13f,7,CL_BROWN,128);
    tube(&b,vec(0,2.1f,0),vec(.8f,3.5f,.2f),.11f,.06f,5,CL_BROWN,128);
    uint32_t start=m->tri_count;
    cl_mesh_append(m,&assets->models[CL_MODEL_CANOPY],x,y+.35f,z,scale*1.12f,variant&3,0);
    int delta=(int)(variant%25)-12;
    for (uint32_t i=start;i<m->tri_count;i++)
        m->tris[i].tint=(uint8_t)OG_CLAMP((int)m->tris[i].tint+delta,0,255);
}

void cl_build_rock(ClMesh *m, float x, float y, float z, uint8_t variant) {
    Build b=build_at(m,x,y,z,0);
    ellipsoid(&b,vec(0,.22f,0),vec(.65f,.5f,.53f),8,4,OG_MAT_STONE,(uint8_t)(112+variant%30));
}

static void city_prop(ClMesh *m, const OgCityProp *p, double ox, double oz,
                      const ClAssets *assets, bool low) {
    Build b=build_at(m,(float)(p->x-ox),OG_CITY_GROUND,(float)(p->z-oz),p->yaw);
    switch (p->type) {
    case OG_PROP_TREE:
        bx(&b,-.65f,.0f,-.65f,.65f,.09f,.65f,CL_DARK);
        cl_build_tree(m,assets,(float)(p->x-ox),OG_CITY_GROUND,(float)(p->z-oz),p->variant);
        break;
    case OG_PROP_LAMP:
        tube(&b,vec(0,0,0),vec(0,6.4f,0),.13f,.075f,8,CL_DARK,128);
        tube(&b,vec(0,6.25f,0),vec(0,6.55f,1.6f),.075f,.06f,6,CL_DARK,128);
        bx(&b,-.25f,6.4f,1.25f,.25f,6.58f,2.15f,CL_DARK);
        boxf(&b,-.21f,6.34f,1.3f,.21f,6.41f,2.1f,CL_LAMP,128,63,CL_TRI_EMISSIVE);
        break;
    case OG_PROP_BENCH: {
        /* Seat faces away from the road on sidewalks; use the prop direction. */
        for (int k=0;k<3;k++) {
            float z=-.27f+(float)k*.19f;
            bx(&b,-.95f,.44f,z,.95f,.51f,z+.16f,CL_BROWN);
        }
        bx(&b,-.95f,.62f,-.32f,.95f,.73f,-.25f,CL_BROWN);
        bx(&b,-.95f,.79f,-.32f,.95f,.91f,-.25f,CL_BROWN);
        for (int s=-1;s<=1;s+=2) {
            float x=(float)s*.7f;
            bx(&b,x-.05f,0,-.25f,x+.05f,.45f,.25f,CL_DARK);
            bx(&b,x-.05f,.45f,-.32f,x+.05f,.9f,-.24f,CL_DARK);
        }
        break;
    }
    case OG_PROP_SIGNAL:
        tube(&b,vec(0,0,0),vec(0,4.5f,0),.12f,.09f,8,CL_DARK,128);
        bx(&b,-.23f,3.25f,-.23f,.23f,4.35f,.23f,CL_DARK);
        bx(&b,-.38f,4.35f,-.38f,.38f,4.45f,.38f,CL_DARK);
        break;
    case OG_PROP_PLANTER:
        bx(&b,-.75f,0,-.75f,.75f,.6f,.75f,CL_CONCRETE);
        bx(&b,-.65f,.6f,-.65f,.65f,.66f,.65f,OG_MAT_SOIL);
        if (!low) {
            ellipsoid(&b,vec(-.25f,.9f,0),vec(.48f,.4f,.5f),6,3,OG_MAT_LEAVES,128);
            ellipsoid(&b,vec(.3f,.88f,.1f),vec(.43f,.36f,.45f),6,3,CL_GREEN,128);
        }
        break;
    case OG_PROP_BIN:
        tube(&b,vec(0,0,0),vec(0,.95f,0),.27f,.29f,8,CL_GREEN,110);
        tube(&b,vec(0,.95f,0),vec(0,1.03f,0),.31f,.31f,8,CL_DARK,128);
        break;
    default: break;
    }
}

static bool owns(const OgTerrain *t, double x, double z) {
    return og_chunk_of(x)==t->cx && og_chunk_of(z)==t->cz;
}

static void site_structures(ClMesh *m, const OgWorld *w, const OgTerrain *t, double ox, double oz) {
    OgSite s;
    if (!og_site_near(ox+8,oz+8,16,&s)) return;
    static const uint8_t mats[OG_SITE_COUNT][3] = {
        {CL_RED, CL_SILVER, OG_MAT_WOOD},
        {CL_BROWN, CL_CONCRETE, CL_METAL},
        {CL_CONCRETE, OG_MAT_BRICK, CL_DARK},
        {CL_BLUE, CL_WHITE, CL_SILVER},
        {CL_GREEN, CL_CONCRETE, CL_DARK}
    };
    OgAABB boxes[OG_SITE_BOXES];
    int n = og_site_boxes(&s, boxes);
    Build b = build_at(m,0,0,0,0);
    for (int i = 0; i < n; i++) {
        OgAABB q = boxes[i];
        if (!owns(t,(q.min.x+q.max.x)*.5,(q.min.z+q.max.z)*.5)) continue;
        float x0=(float)(q.min.x-ox), z0=(float)(q.min.z-oz), x1=(float)(q.max.x-ox), z1=(float)(q.max.z-oz);
        float y0=(float)q.min.y, y1=(float)q.max.y;
        uint8_t mat = mats[s.kind][i%3];
        if (s.kind == OG_SITE_FORT && i < 5) mat = CL_CONCRETE;
        bx(&b,x0,y0,z0,x1,y1,z1,mat);
        bx(&b,x0-.2f,y1,z0-.2f,x1+.2f,y1+.4f,z1+.2f,s.kind==OG_SITE_FARM?OG_MAT_ROOF:CL_DARK);
        if (s.kind == OG_SITE_STADIUM) {
            for (float y = y0+2; y < y1; y += 2)
                bx(&b,x0-.1f,y,z0-.1f,x1+.1f,y+.3f,z1+.1f,CL_WHITE);
        }
        if (s.kind == OG_SITE_FACTORY && i >= 2)
            bx(&b,x0-.05f,y1-3,z0-.05f,x1+.05f,y1-1.5f,z1+.05f,CL_RED);
    }
    if (s.kind == OG_SITE_STADIUM) {
        for (int side=-1; side<=1; side+=2) {
            double gx = s.x + side*32;
            if (!owns(t,gx,s.z)) continue;
            float x=(float)(gx-ox), z=(float)(s.z-oz);
            bx(&b,x-.1f,OG_CITY_GROUND,z-3.7f,x+.1f,OG_CITY_GROUND+2.5f,z-3.5f,CL_WHITE);
            bx(&b,x-.1f,OG_CITY_GROUND,z+3.5f,x+.1f,OG_CITY_GROUND+2.5f,z+3.7f,CL_WHITE);
            bx(&b,x-.1f,OG_CITY_GROUND+2.4f,z-3.7f,x+.1f,OG_CITY_GROUND+2.6f,z+3.7f,CL_WHITE);
        }
    }
    (void)w;
}

void cl_city_chunk(ClMesh *m, const OgWorld *w, const OgTerrain *t, const ClAssets *assets, bool low) {
    double ox=(double)t->cx*16, oz=(double)t->cz*16;
    site_structures(m,w,t,ox,oz);
    int32_t x0=(int32_t)floor((ox-40)/80), x1=(int32_t)floor((ox+56)/80);
    int32_t z0=(int32_t)floor((oz-40)/80), z1=(int32_t)floor((oz+56)/80);
    for (int32_t cx=x0;cx<=x1;cx++) for (int32_t cz=z0;cz<=z1;cz++) {
        if (!og_city_block(cx,cz)) continue;
        for (int s=0;s<4;s++) {
            OgBuilding d;
            if (!og_city_building(w->seed,cx,cz,s,&d)) continue;
            OgVec3 center=og_city_point(&d,0,d.depth*.5);
            if (!owns(t,center.x,center.z)) continue;
            Build b=build_at(m,(float)(d.x-ox),OG_CITY_GROUND,(float)(d.z-oz),og_city_inward_yaw(&d));
            building(&b,&d,low);
        }
        OgCityProp props[OG_CITY_PROPS];
        int n=og_city_props(w->seed,cx,cz,props);
        for (int i=0;i<n;i++)
            if (owns(t,props[i].x,props[i].z)) city_prop(m,&props[i],ox,oz,assets,low);
        if (og_city_park(w->seed,cx,cz)) {
            double fx=cx*80.0+40, fz=cz*80.0+40;
            if (owns(t,fx,fz)) {
                Build b=build_at(m,(float)(fx-ox),OG_CITY_GROUND,(float)(fz-oz),0);
                tube(&b,vec(0,0,0),vec(0,.75f,0),4,4,20,CL_CREAM,128);
                for (int i=0;i<20;i++) {
                    float a=TAU*(float)i/20, c=TAU*(float)(i+1)/20;
                    face(&b,vec(0,.7f,0),vec(3.7f*cosf(a),.7f,3.7f*sinf(a)),
                         vec(3.7f*cosf(c),.7f,3.7f*sinf(c)),vec(0,.7f,0),vec(0,1,0),OG_MAT_WATER,128,0);
                }
                tube(&b,vec(0,.7f,0),vec(0,2.0f,0),.45f,.25f,10,CL_CREAM,128);
                ellipsoid(&b,vec(0,2.1f,0),vec(1.4f,.25f,1.4f),12,4,CL_CREAM,128);
                tube(&b,vec(0,2.2f,0),vec(0,3.3f,0),.15f,.04f,8,CL_GLASS_BLUE,128);
            }
        }
    }
}

void cl_build_car(ClMesh *m, unsigned color) {
    cl_mesh_free(m);
    static const uint8_t colors[8]={CL_RED,CL_BLUE,CL_SILVER,CL_WHITE,CL_TEAL,CL_DARK,CL_ORANGE,CL_GREEN};
    uint8_t paint=colors[color%8];
    Build b=build_at(m,0,0,0,0);

    /* Lower body with tapered ends. */
    float zs[6]={-2.2f,-2.0f,-1.25f,1.15f,1.95f,2.2f};
    float ws[6]={.72f,.9f,.93f,.93f,.87f,.7f};
    float top[6]={.78f,.94f,1.0f,.98f,.86f,.72f};
    for (int i=0;i<5;i++) {
        float z0=zs[i],z1=zs[i+1];
        for (int s=-1;s<=1;s+=2) {
            float side=(float)s;
            face(&b,vec(side*ws[i],.35f,z0),vec(side*ws[i],top[i],z0),
                 vec(side*ws[i+1],top[i+1],z1),vec(side*ws[i+1],.35f,z1),
                 vec(side,0,0),paint,128,0);
        }
        face(&b,vec(-ws[i],top[i],z0),vec(ws[i],top[i],z0),
             vec(ws[i+1],top[i+1],z1),vec(-ws[i+1],top[i+1],z1),vec(0,1,0),paint,128,0);
    }
    face(&b,vec(-.7f,.35f,2.2f),vec(.7f,.35f,2.2f),vec(.7f,.72f,2.2f),vec(-.7f,.72f,2.2f),vec(0,0,1),paint,128,0);
    face(&b,vec(-.72f,.35f,-2.2f),vec(.72f,.35f,-2.2f),vec(.72f,.78f,-2.2f),vec(-.72f,.78f,-2.2f),vec(0,0,-1),paint,128,0);

    /* Sloped windshield, rear window and roof. */
    V a=vec(-.79f,.99f,1.05f), c=vec(.79f,.99f,1.05f);
    V d=vec(.64f,1.48f,.38f), e=vec(-.64f,1.48f,.38f);
    V f=vec(-.65f,1.48f,-.85f), g=vec(.65f,1.48f,-.85f);
    V h=vec(.8f,.99f,-1.55f), k=vec(-.8f,.99f,-1.55f);
    face(&b,a,c,d,e,vec(0,1,1),CL_GLASS_DARK,128,0);
    face(&b,e,d,g,f,vec(0,1,0),paint,128,0);
    face(&b,f,g,h,k,vec(0,1,-1),CL_GLASS_DARK,128,0);
    face(&b,c,h,g,d,vec(1,0,0),CL_GLASS_BLUE,100,0);
    face(&b,a,k,f,e,vec(-1,0,0),CL_GLASS_BLUE,100,0);
    for (int s=-1;s<=1;s+=2) {
        float side=(float)s;
        tube(&b,vec(side*.81f,.98f,-.25f),vec(side*.65f,1.49f,-.25f),.045f,.045f,4,paint,128);
        for (int j=-1;j<=1;j+=2) {
            float z=(float)j*1.38f;
            tube(&b,vec(side*.78f,.35f,z),vec(side*1.0f,.35f,z),.35f,.35f,12,CL_DARK,128);
            /* Wheel outer caps. */
            for (int q=0;q<12;q++) {
                float t0=TAU*(float)q/12,t1=TAU*(float)(q+1)/12;
                float x=side*1.005f;
                face(&b,vec(x,.35f,z),vec(x,.35f+.35f*cosf(t0),z+.35f*sinf(t0)),
                     vec(x,.35f+.35f*cosf(t1),z+.35f*sinf(t1)),vec(x,.35f,z),vec(side,0,0),CL_DARK,128,0);
                x=side*1.02f;
                face(&b,vec(x,.35f,z),vec(x,.35f+.21f*cosf(t0),z+.21f*sinf(t0)),
                     vec(x,.35f+.21f*cosf(t1),z+.21f*sinf(t1)),vec(x,.35f,z),vec(side,0,0),CL_SILVER,128,0);
            }
        }
        float x=side*.57f;
        boxf(&b,x-.22f,.62f,2.19f,x+.22f,.76f,2.23f,CL_LAMP,128,63,CL_TRI_EMISSIVE);
        boxf(&b,x-.22f,.62f,-2.23f,x+.22f,.77f,-2.19f,CL_SIGNAL_RED,128,63,0);
        bx(&b,side>0?.88f:-1.08f,1.0f,.65f,side>0?1.08f:-.88f,1.1f,.82f,paint);
    }
    bx(&b,-.72f,.3f,2.12f,.72f,.43f,2.25f,CL_DARK);
    bx(&b,-.72f,.3f,-2.25f,.72f,.43f,-2.12f,CL_DARK);
    bx(&b,-.3f,.48f,2.21f,.3f,.59f,2.24f,CL_DARK);
    bx(&b,-.25f,.45f,-2.25f,.25f,.57f,-2.22f,CL_WHITE);
    cl_mesh_shrink(m);
}

void cl_build_character(ClMesh *m, uint32_t variant, float animation) {
    cl_mesh_free(m);
    static const uint8_t shirts[]={CL_TEAL,CL_RED,CL_BLUE,CL_ORANGE,CL_CREAM,CL_PURPLE,CL_GREEN,CL_WHITE};
    static const uint8_t skins[]={CL_SKIN_LIGHT,CL_SKIN_MEDIUM,CL_SKIN_DARK,CL_SKIN_LIGHT,CL_SKIN_MEDIUM};
    uint8_t shirt=shirts[variant%8], skin=skins[(variant/3)%5];
    uint8_t pants=(variant%3)==0?CL_DARK:(variant%3)==1?CL_DENIM:CL_BROWN;
    Build b=build_at(m,0,0,0,0);
    float swing=sinf(animation)*.28f;
    for (int s=-1;s<=1;s+=2) {
        float side=(float)s;
        float leg=side*swing, arm=-side*swing;
        V hip=vec(side*.105f,.91f,0);
        V knee=vec(side*.11f,.50f,leg*.45f);
        V ankle=vec(side*.11f,.10f,leg);
        tube(&b,hip,knee,.095f,.075f,7,pants,128);
        tube(&b,knee,ankle,.073f,.055f,7,pants,128);
        ellipsoid(&b,vec(side*.11f,.065f,leg+.045f),vec(.075f,.065f,.14f),7,3,CL_DARK,128);
        V shoulder=vec(side*.235f,1.39f,0);
        V elbow=vec(side*.28f,1.12f,arm*.45f);
        V hand=vec(side*.29f,.88f,arm*.8f+.03f);
        tube(&b,shoulder,elbow,.078f,.062f,7,shirt,128);
        tube(&b,elbow,hand,.058f,.043f,7,(variant%2)?shirt:skin,128);
        ellipsoid(&b,hand,vec(.045f,.065f,.04f),6,3,skin,128);
    }
    ellipsoid(&b,vec(0,.94f,0),vec(.19f,.13f,.115f),8,4,pants,128);
    tube(&b,vec(0,.94f,0),vec(0,1.40f,0),.17f,.22f,10,shirt,128);
    ellipsoid(&b,vec(0,1.39f,0),vec(.25f,.10f,.13f),10,4,shirt,128);
    /* Flatten the torso visually by scaling is unnecessary; add a narrower front layer. */
    tube(&b,vec(0,1.43f,0),vec(0,1.54f,0),.065f,.06f,7,skin,128);
    ellipsoid(&b,vec(0,1.64f,0),vec(.105f,.135f,.115f),10,6,skin,128);
    ellipsoid(&b,vec(0,1.72f,-.018f),vec(.112f,.075f,.12f),10,4,CL_HAIR, (uint8_t)(110+(variant%4)*15));
    ellipsoid(&b,vec(0,1.64f,-.075f),vec(.105f,.12f,.055f),8,4,CL_HAIR,(uint8_t)(110+(variant%4)*15));
    ellipsoid(&b,vec(0,1.635f,.115f),vec(.022f,.035f,.03f),5,3,skin,128);
    for (int s=-1;s<=1;s+=2)
        ellipsoid(&b,vec((float)s*.043f,1.665f,.105f),vec(.014f,.012f,.012f),4,2,CL_DARK,128);
    cl_mesh_shrink(m);
}
