#include "og/civ.h"
#include <stdarg.h>

#define MONEY_MAX 2000000000u
#define STOCK_MAX 1000000u

static const char *const goods[CIV_GOODS] = {
    "Food", "Timber", "Ore", "Fuel", "Steel", "Textiles", "Electronics", "Vehicles", "Medicine", "Arms"
};
static const uint16_t base_price[CIV_GOODS] = {5, 6, 8, 10, 22, 14, 45, 120, 35, 60};

typedef struct {
    const char *name;
    int8_t output;
    int8_t in_a, in_b;
    uint8_t per_worker; /* tenths of a unit per worker per day */
    uint16_t cost;
} Industry;

static const Industry industries[CIV_IND_COUNT] = {
    {"Farm", CIV_FOOD, -1, -1, 40, 800},
    {"Forestry", CIV_TIMBER, -1, -1, 30, 700},
    {"Mine", CIV_ORE, -1, -1, 25, 1200},
    {"Energy plant", CIV_FUEL, -1, -1, 20, 1500},
    {"Steelworks", CIV_STEEL, CIV_ORE, CIV_FUEL, 15, 2500},
    {"Textile mill", CIV_TEXTILES, CIV_FOOD, -1, 18, 1500},
    {"Technology firm", CIV_ELECTRONICS, CIV_STEEL, CIV_FUEL, 8, 4000},
    {"Car factory", CIV_VEHICLES, CIV_STEEL, CIV_ELECTRONICS, 3, 6000},
    {"Pharmacy", CIV_MEDICINE, CIV_FOOD, CIV_FUEL, 8, 3000},
    {"Arms factory", CIV_ARMS, CIV_STEEL, CIV_ELECTRONICS, 6, 5000},
    {"Retail chain", -1, -1, -1, 0, 1000},
    {"Bank", -1, -1, -1, 0, 5000}
};

const char *og_civ_good(int g) { return g >= 0 && g < CIV_GOODS ? goods[g] : "Goods"; }
const char *og_civ_industry(int i) { return i >= 0 && i < CIV_IND_COUNT ? industries[i].name : "Company"; }
int og_civ_industry_output(int i) { return i >= 0 && i < CIV_IND_COUNT ? industries[i].output : -1; }
const char *og_civ_government(int g) {
    static const char *const n[CIV_GOV_COUNT] = {"Republic", "Monarchy", "Federation", "Council"};
    return g >= 0 && g < CIV_GOV_COUNT ? n[g] : "Government";
}
const char *og_civ_relation(int r) {
    static const char *const n[] = {"Neutral", "Trade pact", "Alliance", "At war"};
    return r >= 0 && r <= CIV_REL_WAR ? n[r] : "Neutral";
}
const char *og_civ_job(int j) {
    static const char *const n[CIV_JOB_COUNT] = {"Unemployed", "Employee", "Soldier", "Athlete", "Head of state",
        "Police officer", "Doctor", "Teacher", "Scientist", "Artist", "Journalist", "Engineer"};
    return j >= 0 && j < CIV_JOB_COUNT ? n[j] : "Unemployed";
}
const char *og_civ_skill(int s) {
    static const char *const n[CIV_SKILLS] = {"Trading", "Industry", "Combat", "Athletics", "Politics"};
    return s >= 0 && s < CIV_SKILLS ? n[s] : "Skill";
}
const char *og_civ_law(int bit) {
    static const char *const n[] = {"Free trade", "Welfare", "Conscription", "Open borders", "Public schools"};
    return bit >= 0 && bit < 5 ? n[bit] : "Law";
}
const char *og_civ_weather(int w) {
    static const char *const n[] = {"Clear", "Cloudy", "Rain", "Storm", "Heatwave", "Snow"};
    return w >= 0 && w < 6 ? n[w] : "Clear";
}
const char *og_civ_quest(int q) {
    static const char *const n[] = {"None", "Supply goods", "Visit a country", "Win a battle", "Score goals",
                                    "Work shifts", "Learn a language", "Build in the countryside"};
    return q >= 0 && q <= 7 ? n[q] : "None";
}
const char *og_civ_car(int m) {
    static const char *const n[] = {"None", "Compact", "Sedan", "Sports car", "Supercar"};
    return m >= 0 && m <= 4 ? n[m] : "None";
}

typedef struct { OgWriter *w; OgReader *r; } Ser;
static void more_init(OgCiv *c);
static void more_player_init(CivPlayer *p);
static void more_day(OgWorld *w);
static bool more_apply(OgWorld *w, int actor, const CivAction *a, const char **reason);
static bool more_validate(const OgCiv *c, int members);
static void more_serialize(Ser *s, OgCiv *c);
static void extra_init(OgCiv *c, uint64_t seed);
static void extra_player_init(CivPlayer *p);
static void extra_day(OgWorld *w);
static bool extra_apply(OgWorld *w, int actor, const CivAction *a, const char **reason);
static bool extra_validate(const OgCiv *c, int members);
static void extra_serialize(Ser *s, OgCiv *c);
static void life_init(OgCiv *c);
static void life_day(OgWorld *w);
static bool life_apply(OgWorld *w, int actor, const CivAction *a, const char **reason);
static bool life_validate(const OgCiv *c, int members);
static void life_serialize(Ser *s, OgCiv *c);

static uint32_t rnd(OgCiv *c, uint32_t n) {
    c->rng = og_mix64(c->rng + 0x9e3779b97f4a7c15ull);
    if (!c->rng) c->rng = 1;
    return n ? (uint32_t)(c->rng % n) : 0;
}

static uint32_t addm(uint32_t a, uint64_t b) {
    uint64_t r = (uint64_t)a + b;
    return r > MONEY_MAX ? MONEY_MAX : (uint32_t)r;
}
static uint32_t subm(uint32_t a, uint64_t b) { return b >= a ? 0 : (uint32_t)(a - b); }
static uint8_t adj(uint8_t v, int d) { return (uint8_t)OG_CLAMP((int)v + d, 0, 100); }
static int8_t adjo(int8_t v, int d) { return (int8_t)OG_CLAMP((int)v + d, -100, 100); }

static void news(OgCiv *c, const char *fmt, ...) {
    memmove(&c->news[1], &c->news[0], sizeof(CivNews) * (CIV_NEWS - 1));
    memset(&c->news[0], 0, sizeof(CivNews));
    c->news[0].day = c->day;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(c->news[0].text, sizeof(c->news[0].text), fmt, ap);
    va_end(ap);
    size_t len = strlen(c->news[0].text);
    while (len && !og_text_valid(c->news[0].text, sizeof(c->news[0].text), true)) c->news[0].text[--len] = 0;
    if (c->news_count < CIV_NEWS) c->news_count++;
}

static void clean(char *s, size_t cap, const char *fallback) {
    size_t n = strlen(s);
    while (n && !og_text_valid(s, cap, false)) s[--n] = 0;
    if (!n) og_copy(s, cap, fallback);
}

/* ---------- Languages ---------- */

static const char *const syllables[OG_COUNTRIES][8] = {
    {"ka", "lo", "mi", "ren", "ta", "su", "vel", "an"},
    {"dor", "vik", "hal", "sten", "ur", "ga", "rik", "mo"},
    {"shi", "na", "ko", "yu", "ra", "te", "ho", "mi"},
    {"ba", "zu", "ke", "ndi", "ma", "lo", "wa", "si"},
    {"el", "ar", "is", "on", "qua", "ri", "sol", "ve"},
    {"thu", "gal", "or", "en", "bri", "ash", "wyn", "ce"},
    {"pa", "lu", "ni", "oa", "fe", "tu", "hi", "ma"},
    {"zha", "vo", "kre", "lin", "da", "sk", "ov", "ya"},
    {"am", "ir", "sa", "dun", "qa", "fel", "ra", "no"}
};

void og_civ_word(uint64_t seed, int language, int word, char *out, size_t cap) {
    if (!cap) return;
    out[0] = 0;
    language = OG_CLAMP(language, 0, OG_COUNTRIES - 1);
    uint64_t h = og_mix64(seed ^ ((uint64_t)language << 32) ^ (uint64_t)(uint32_t)word * 2654435761u);
    int n = 2 + (int)(h % 2);
    size_t len = 0;
    for (int i = 0; i < n; i++) {
        const char *s = syllables[language][(h >> (8 + i * 5)) & 7];
        size_t k = strlen(s);
        if (len + k + 1 >= cap) break;
        memcpy(out + len, s, k + 1);
        len += k;
    }
}

static void proper(uint64_t seed, int language, int word, char *out, size_t cap) {
    og_civ_word(seed, language, word, out, cap);
    if (out[0] >= 'a' && out[0] <= 'z') out[0] = (char)(out[0] - 'a' + 'A');
}

void og_civ_phrase(const OgWorld *w, int country, int phrase, char *out, size_t cap) {
    char a[16], b[16], d[16];
    og_civ_word(w->seed, country, phrase * 3, a, sizeof(a));
    og_civ_word(w->seed, country, phrase * 3 + 1, b, sizeof(b));
    og_civ_word(w->seed, country, phrase * 3 + 2, d, sizeof(d));
    if (a[0]) a[0] = (char)(a[0] - 'a' + 'A');
    snprintf(out, cap, "%s %s %s.", a, b, d);
}

static void person(OgCiv *c, uint64_t seed, int language, char *out) {
    char f[12], l[12];
    proper(seed, language, (int)rnd(c, 100000), f, sizeof(f));
    proper(seed, language, (int)rnd(c, 100000), l, sizeof(l));
    snprintf(out, CIV_NAME, "%s %s", f, l);
}

/* ---------- Setup ---------- */

static int free_company(OgCiv *c) {
    for (int i = 0; i < CIV_COMPANIES; i++) if (!c->companies[i].active) return i;
    return -1;
}

static void make_company(OgCiv *c, int i, int country, int industry, uint8_t owner, const char *name) {
    CivCompany *k = &c->companies[i];
    memset(k, 0, sizeof(*k));
    k->active = 1;
    k->country = (uint8_t)country;
    k->industry = (uint8_t)industry;
    k->owner = owner;
    k->level = 1;
    k->workers = 20;
    k->wage = 12;
    k->cash = industries[industry].cost / 2;
    k->shares = 1000;
    k->share_price = (uint16_t)OG_MAX(1, industries[industry].cost / 100);
    k->morale = 60;
    k->listed = owner == CIV_NONE;
    snprintf(k->name, sizeof(k->name), "%s", name);
    clean(k->name, sizeof(k->name), "Company");
}

void og_civ_init(OgCiv *c, uint64_t seed) {
    static const char *const cultures[] = {
        "Maritime traders", "Mountain clans", "River scholars", "Desert nomads", "Forest guilds",
        "Industrial cities", "Island fishers", "Plains riders", "Temple keepers"
    };
    memset(c, 0, sizeof(*c));
    c->rng = og_mix64(seed ^ 0xc1f1c1f1ull) | 1;
    c->day = 1;
    c->season = 1;
    c->champion = CIV_NONE;
    for (int i = 0; i < OG_COUNTRIES; i++) {
        CivCountry *n = &c->countries[i];
        proper(seed, i, 1, n->name, sizeof(n->name));
        size_t len = strlen(n->name);
        if (len + 3 < sizeof(n->name)) strcat(n->name, i % 2 ? "ia" : "or");
        proper(seed, i, 2, n->capital, sizeof(n->capital));
        proper(seed, i, 3, n->currency, sizeof(n->currency));
        for (int k = 0; k < 3; k++) {
            char ch = n->currency[k] ? n->currency[k] : 'X';
            n->code[k] = (char)(ch >= 'a' && ch <= 'z' ? ch - 32 : ch);
        }
        n->code[3] = 0;
        proper(seed, i, 4, n->language, sizeof(n->language));
        og_copy(n->culture, sizeof(n->culture), cultures[(i + seed % 9) % 9]);
        person(c, seed, i, n->leader);
        n->government = (uint8_t)(i == 0 ? CIV_GOV_REPUBLIC : rnd(c, CIV_GOV_COUNT));
        n->ruler = n->candidate = CIV_NONE;
        n->tax = (uint8_t)(10 + rnd(c, 15));
        n->tariff = (uint8_t)rnd(c, 15);
        n->laws = (uint8_t)(rnd(c, 32) & CIV_LAW_ALL);
        n->stability = (uint8_t)(55 + rnd(c, 30));
        n->approval = (uint8_t)(40 + rnd(c, 30));
        n->education = (uint8_t)(30 + rnd(c, 40));
        n->health = (uint8_t)(50 + rnd(c, 30));
        n->culture_level = (uint8_t)(30 + rnd(c, 40));
        n->tech = (uint8_t)(20 + rnd(c, 40));
        n->infrastructure = (uint8_t)(30 + rnd(c, 40));
        n->crime = (uint8_t)(10 + rnd(c, 25));
        n->interest = (uint8_t)(2 + rnd(c, 5));
        n->controller = (uint8_t)i;
        for (int p = 0; p < CIV_PROVINCES; p++) n->provinces[p] = (uint8_t)i;
        n->population = 200000 + rnd(c, 800000);
        n->treasury = 200000 + rnd(c, 300000);
        n->army = 2000 + rnd(c, 6000);
        n->rate = (uint16_t)(i == 0 ? 1000 : 600 + rnd(c, 900));
        n->inflation = (uint16_t)(10 + rnd(c, 30));
        n->unemployment = (uint16_t)(30 + rnd(c, 60));
        n->election_in = (uint16_t)(20 + rnd(c, 40));
        for (int g = 0; g < CIV_GOODS; g++) {
            n->stock[g] = 2000 + rnd(c, 4000);
            n->price[g] = (uint16_t)(base_price[g] * 1000 / n->rate + 1);
        }
        for (int j = 0; j < OG_COUNTRIES; j++)
            n->opinion[j] = (int8_t)(j == i ? 100 : (int)rnd(c, 81) - 40);
    }
    for (int i = 0; i < OG_COUNTRIES; i++)
        for (int j = i + 1; j < OG_COUNTRIES; j++) {
            c->countries[j].opinion[i] = c->countries[i].opinion[j];
            if (c->countries[i].opinion[j] > 25) {
                c->countries[i].relation[j] = c->countries[j].relation[i] = CIV_REL_TRADE;
            }
        }
    int slot = 0;
    for (int i = 0; i < OG_COUNTRIES; i++) {
        for (int k = 0; k < 6; k++) {
            int ind = (k * 2 + i) % CIV_IND_COUNT;
            if (k == 0) ind = CIV_IND_FARM;
            if (k == 1) ind = CIV_IND_MINING;
            if (k == 2) ind = CIV_IND_ENERGY;
            char word[12], name[CIV_NAME];
            proper(seed, i, 100 + k, word, sizeof(word));
            snprintf(name, sizeof(name), "%s %s", word, industries[ind].name);
            make_company(c, slot++, i, ind, CIV_NONE, name);
        }
        CivTeam *t = &c->teams[i];
        snprintf(t->name, sizeof(t->name), "%.14s United", c->countries[i].capital);
        t->country = (uint8_t)i;
        t->owner = CIV_NONE;
        t->rating = (uint8_t)(40 + rnd(c, 40));
        t->budget = 20000 + rnd(c, 30000);
        t->last_opponent = CIV_NONE;
    }
    more_init(c);
    extra_init(c, seed);
    life_init(c);
    news(c, "A new age begins for nine nations.");
}

static void init_player(CivPlayer *p) {
    memset(p, 0, sizeof(*p));
    p->active = 1;
    p->citizenship = 0;
    p->employer = CIV_NONE;
    p->home = CIV_NONE;
    p->team = CIV_NONE;
    p->partner = CIV_NONE;
    p->reputation = 20;
    p->health = 100;
    p->languages[0] = 100;
    p->wallet[0] = 500;
    for (int i = 0; i < CIV_HOLDINGS; i++) p->holding_company[i] = CIV_NONE;
    more_player_init(p);
    extra_player_init(p);
}

void og_civ_ensure_players(OgWorld *w) {
    OgCiv *c = w->civ;
    if (!c || !c->rng) return;
    for (int i = 0; i < OG_MAX_MEMBERS; i++) {
        if (i < w->member_count && !c->players[i].active) init_player(&c->players[i]);
        if (i >= w->member_count && c->players[i].active) memset(&c->players[i], 0, sizeof(CivPlayer));
    }
}

/* ---------- Queries ---------- */

int og_civ_player_country(const OgWorld *w, int actor) {
    const OgMember *m = &w->members[actor];
    return og_country_at(m->x, m->z);
}

uint32_t og_civ_price(const OgCiv *c, int country, int good) {
    if (country < 0 || country >= OG_COUNTRIES || good < 0 || good >= CIV_GOODS) return 0;
    return OG_MAX(1u, (uint32_t)c->countries[country].price[good]);
}

uint32_t og_civ_convert(const OgCiv *c, int from, int to, uint32_t amount) {
    uint64_t v = (uint64_t)amount * c->countries[from].rate / OG_MAX(1, c->countries[to].rate);
    return v > MONEY_MAX ? MONEY_MAX : (uint32_t)v;
}

static uint32_t local(const OgCiv *c, int country, uint32_t base) {
    uint64_t v = (uint64_t)base * 1000 / OG_MAX(1, c->countries[country].rate);
    return v ? (uint32_t)OG_MIN(v, (uint64_t)MONEY_MAX) : 1;
}

uint32_t og_civ_net_worth(const OgWorld *w, int actor) {
    const OgCiv *c = w->civ;
    const CivPlayer *p = &c->players[actor];
    uint64_t total = w->members[actor].life.cash;
    for (int i = 0; i < OG_COUNTRIES; i++) total += (uint64_t)p->wallet[i] * c->countries[i].rate / 1000;
    total += (uint64_t)p->savings * c->countries[p->citizenship].rate / 1000;
    for (int i = 0; i < CIV_HOLDINGS; i++) {
        if (p->holding_company[i] >= CIV_COMPANIES) continue;
        const CivCompany *k = &c->companies[p->holding_company[i]];
        total += (uint64_t)k->share_price * p->holding_shares[i] * c->countries[k->country].rate / 1000;
    }
    for (int i = 0; i < CIV_COMPANIES; i++) {
        const CivCompany *k = &c->companies[i];
        if (k->active && k->owner == actor) total += (uint64_t)k->cash * c->countries[k->country].rate / 1000;
    }
    uint64_t debt = (uint64_t)p->loan * c->countries[p->citizenship].rate / 1000;
    total = total > debt ? total - debt : 0;
    return (uint32_t)OG_MIN(total, (uint64_t)MONEY_MAX);
}

int og_civ_shop_price(const OgWorld *w, int actor, int item) {
    int base = og_city_item_price(item);
    if (!w->civ || !w->civ->rng || actor < 0) return base;
    const CivCountry *n = &w->civ->countries[og_civ_player_country(w, actor)];
    uint32_t food = (uint32_t)n->price[CIV_FOOD] * n->rate / 1000;
    int price = base * (int)OG_CLAMP(food, 2u, 15u) / base_price[CIV_FOOD];
    return OG_CLAMP(price, OG_MAX(1, base / 2), base * 3);
}

/* ---------- Daily simulation ---------- */

static void set_relation(OgCiv *c, int a, int b, uint8_t r) {
    c->countries[a].relation[b] = c->countries[b].relation[a] = r;
    c->countries[a].war_days[b] = c->countries[b].war_days[a] = 0;
}

static void declare_war(OgCiv *c, int a, int b) {
    set_relation(c, a, b, CIV_REL_WAR);
    c->countries[a].opinion[b] = c->countries[b].opinion[a] = -80;
    news(c, "%s declared war on %s.", c->countries[a].name, c->countries[b].name);
    for (int k = 0; k < OG_COUNTRIES; k++) {
        if (k == a || k == b) continue;
        if (c->countries[b].relation[k] == CIV_REL_ALLIANCE && c->countries[a].relation[k] != CIV_REL_WAR &&
            c->countries[k].ruler == CIV_NONE) {
            set_relation(c, a, k, CIV_REL_WAR);
            news(c, "%s joined the war to defend %s.", c->countries[k].name, c->countries[b].name);
        }
    }
}

static void make_peace(OgCiv *c, int a, int b) {
    set_relation(c, a, b, CIV_REL_NEUTRAL);
    c->countries[a].opinion[b] = c->countries[b].opinion[a] = -30;
    news(c, "%s and %s signed a peace treaty.", c->countries[a].name, c->countries[b].name);
}

static bool capture_province(OgCiv *c, int winner, int loser) {
    for (int t = 0; t < OG_COUNTRIES; t++) {
        CivCountry *n = &c->countries[t];
        for (int p = 0; p < CIV_PROVINCES; p++) {
            if (n->provinces[p] == loser) {
                n->provinces[p] = (uint8_t)winner;
                int held = 0;
                for (int q = 0; q < CIV_PROVINCES; q++) if (n->provinces[q] == winner) held++;
                if (held > CIV_PROVINCES / 2) n->controller = (uint8_t)winner;
                news(c, "%s captured a province from %s.", c->countries[winner].name, c->countries[loser].name);
                return true;
            }
        }
    }
    return false;
}

static int provinces_of(const OgCiv *c, int country) {
    int n = 0;
    for (int t = 0; t < OG_COUNTRIES; t++)
        for (int p = 0; p < CIV_PROVINCES; p++) if (c->countries[t].provinces[p] == country) n++;
    return n;
}

static void simulate_company(OgCiv *c, int i) {
    CivCompany *k = &c->companies[i];
    CivCountry *n = &c->countries[k->country];
    const Industry *ind = &industries[k->industry];
    uint32_t wage = local(c, k->country, k->wage);
    uint64_t costs = (uint64_t)wage * k->workers / 4;
    uint64_t revenue = 0;
    k->output = 0;
    if (ind->output >= 0) {
        uint32_t units = (uint32_t)k->workers * ind->per_worker / 10;
        units = units * (80 + n->tech / 2 + k->level * 15 + k->morale / 4) / 100;
        if (k->industry == CIV_IND_FARM && (n->weather == 3 || n->weather == 4)) units = units * 2 / 3;
        /* Each country specializes in one industry. */
        if (k->industry == k->country % CIV_IND_DEFENSE) units = units * 13 / 10;
        int8_t inputs[2] = {ind->in_a, ind->in_b};
        for (int q = 0; q < 2; q++) {
            if (inputs[q] < 0) continue;
            uint32_t need = units / 2 + 1;
            if (n->stock[inputs[q]] < need) {
                units = n->stock[inputs[q]] * 2;
                need = n->stock[inputs[q]];
            }
            n->stock[inputs[q]] -= need;
            costs += (uint64_t)need * n->price[inputs[q]] / 2;
        }
        units = OG_MIN(units, 60000u);
        k->output = (uint16_t)units;
        n->stock[ind->output] = OG_MIN(STOCK_MAX, n->stock[ind->output] + units);
        revenue = (uint64_t)units * n->price[ind->output];
    } else if (k->industry == CIV_IND_RETAIL) {
        revenue = costs + (uint64_t)local(c, k->country, 3) * k->workers * (50 + n->approval) / 100;
    } else {
        revenue = costs + (uint64_t)k->cash * n->interest / 3000 + local(c, k->country, 2) * k->workers;
    }
    k->revenue = (uint32_t)OG_MIN(revenue, (uint64_t)MONEY_MAX);
    if (revenue >= costs) {
        uint64_t profit = revenue - costs;
        uint64_t tax = profit * n->tax / 100;
        n->treasury = addm(n->treasury, tax);
        k->profit = (uint32_t)OG_MIN(profit - tax, (uint64_t)MONEY_MAX);
        k->cash = addm(k->cash, k->profit);
    } else {
        k->profit = 0;
        k->cash = subm(k->cash, costs - revenue);
    }
    n->gdp = addm(n->gdp, revenue);
    uint32_t target = (uint32_t)OG_CLAMP((uint64_t)k->cash / 500 + (uint64_t)k->profit / 20, 1, 60000);
    target = target * (70u + c->cycle / 2u) / 100u;
    k->share_price = (uint16_t)OG_MIN(60000u, (k->share_price * 7u + target) / 8u + 1);
    if (k->age < 255) k->age++;
    if (k->wage > 16 && rnd(c, 4) == 0) k->morale = adj(k->morale, 1);
    if (k->wage < 8 && rnd(c, 4) == 0) k->morale = adj(k->morale, -1);

    if (k->owner == CIV_NONE) {
        if (k->profit > 0 && k->cash > local(c, k->country, ind->cost) && k->workers < 400) k->workers += 2;
        if (!k->profit && k->workers > 8) k->workers -= 2;
        if (k->cash > local(c, k->country, ind->cost * 3u) && k->level < 5) {
            k->cash -= local(c, k->country, ind->cost);
            k->level++;
        }
        if (k->cash > local(c, k->country, 50000)) k->cash -= k->cash / 50;
    }
    if (k->cash == 0) {
        news(c, "%s went bankrupt.", k->name);
        for (int p = 0; p < OG_MAX_MEMBERS; p++) {
            CivPlayer *pl = &c->players[p];
            if (pl->employer == i) { pl->employer = CIV_NONE; pl->job = CIV_JOB_NONE; }
            for (int h = 0; h < CIV_HOLDINGS; h++)
                if (pl->holding_company[h] == i) { pl->holding_company[h] = CIV_NONE; pl->holding_shares[h] = 0; }
        }
        memset(k, 0, sizeof(*k));
    }
}

static void simulate_market(OgCiv *c, int ci) {
    CivCountry *n = &c->countries[ci];
    for (int g = 0; g < CIV_GOODS; g++) {
        uint32_t demand = n->population / (g == CIV_FOOD ? 2000 : 12000) + 5;
        if (g == CIV_ARMS) demand = n->army / 200 + 2;
        uint32_t used = OG_MIN(demand, n->stock[g]);
        n->stock[g] -= used;
        if (g == CIV_FOOD && used < demand) {
            n->stability = adj(n->stability, -2);
            n->health = adj(n->health, -1);
        }
        uint32_t ideal = demand * 30;
        uint32_t base = local(c, ci, base_price[g]);
        uint32_t ratio = (uint32_t)((uint64_t)ideal * 100 / (n->stock[g] + 1));
        ratio = OG_CLAMP(ratio, 40u, 300u);
        uint32_t target = base * ratio / 100 + 1;
        uint32_t next = (n->price[g] * 4u + target) / 5u;
        n->price[g] = (uint16_t)OG_CLAMP(next, 1u, 60000u);
    }
}

static void simulate_trade(OgCiv *c) {
    for (int a = 0; a < OG_COUNTRIES; a++) {
        for (int b = 0; b < OG_COUNTRIES; b++) {
            if (a == b) continue;
            CivCountry *x = &c->countries[a], *y = &c->countries[b];
            uint8_t r = x->relation[b];
            if (r == CIV_REL_WAR || (x->sanctions & (1u << b)) || (y->sanctions & (1u << a))) continue;
            for (int g = 0; g < CIV_GOODS; g++) {
                uint32_t px = (uint32_t)x->price[g] * x->rate / 1000;
                uint32_t py = (uint32_t)y->price[g] * y->rate / 1000;
                uint32_t barrier = r >= CIV_REL_TRADE || (y->laws & CIV_LAW_FREE_TRADE) ? 110 : 120 + y->tariff;
                if (py * 100 <= px * barrier || x->stock[g] < 500) continue;
                uint32_t qty = x->stock[g] / (r >= CIV_REL_TRADE ? 40 : 100);
                x->stock[g] -= qty;
                y->stock[g] = OG_MIN(STOCK_MAX, y->stock[g] + qty);
                y->treasury = addm(y->treasury, (uint64_t)qty * y->price[g] * y->tariff / 100);
            }
        }
    }
}

static void new_leader(OgWorld *w, int ci) {
    OgCiv *c = w->civ;
    CivCountry *n = &c->countries[ci];
    if (n->ruler < OG_MAX_MEMBERS && c->players[n->ruler].job == CIV_JOB_OFFICIAL)
        c->players[n->ruler].job = CIV_JOB_NONE;
    n->ruler = CIV_NONE;
    person(c, w->seed, ci, n->leader);
    n->approval = 55;
}

static void simulate_government(OgWorld *w, int ci) {
    OgCiv *c = w->civ;
    CivCountry *n = &c->countries[ci];
    uint32_t income = (uint32_t)((uint64_t)n->population * n->tax / 2000);
    income = local(c, ci, income) * (uint32_t)(1 + provinces_of(c, ci)) / 5;
    n->treasury = addm(n->treasury, income);
    uint64_t spend = (uint64_t)local(c, ci, 1) * (n->army / 4 + n->population / 400);
    if (n->laws & CIV_LAW_WELFARE) spend += income / 5;
    if (n->laws & CIV_LAW_PUBLIC_SCHOOLS) spend += income / 8;
    if (n->treasury >= spend) n->treasury -= (uint32_t)spend;
    else {
        n->debt = addm(n->debt, spend - n->treasury);
        n->treasury = 0;
        n->stability = adj(n->stability, -1);
    }
    if (n->debt && n->treasury > n->debt) { n->treasury -= n->debt; n->debt = 0; }

    if (n->laws & CIV_LAW_PUBLIC_SCHOOLS && rnd(c, 4) == 0) n->education = adj(n->education, 1);
    if (n->laws & CIV_LAW_WELFARE && rnd(c, 4) == 0) n->health = adj(n->health, 1);
    if (n->laws & CIV_LAW_CONSCRIPTION) n->army = OG_MIN(n->army + 20, 200000u);
    if (rnd(c, 100) < n->education / 4u) n->tech = adj(n->tech, 1);
    if (n->stock[CIV_MEDICINE] > 1000 && rnd(c, 5) == 0) n->health = adj(n->health, 1);

    int mood = 50 + (int)n->health / 5 + (int)n->culture_level / 5 - (int)n->tax + 10 -
               (int)n->unemployment / 10 - (int)n->crime / 4 - (int)n->inflation / 20;
    n->approval = adj(n->approval, mood > n->approval ? 1 : mood < n->approval ? -1 : 0);
    n->stability = adj(n->stability, n->approval > 50 ? 1 : n->approval < 35 ? -1 : 0);
    n->crime = adj(n->crime, n->unemployment > 100 ? 1 : (rnd(c, 3) == 0 ? -1 : 0));
    if (n->health > 40 && n->stability > 30) n->population = OG_MIN(n->population + n->population / 5000 + 1, 50000000u);
    else if (n->population > 10000) n->population -= n->population / 10000;

    uint32_t workers = 0;
    for (int i = 0; i < CIV_COMPANIES; i++)
        if (c->companies[i].active && c->companies[i].country == ci) workers += c->companies[i].workers;
    int unemp = 150 - (int)workers / 3 - (int)n->infrastructure / 2;
    unemp = OG_CLAMP(unemp, 15, 300);
    n->unemployment = (uint16_t)((n->unemployment * 9 + unemp) / 10);

    int infl = 20 + (n->debt ? 30 : 0) - (int)n->interest * 3 + (int)rnd(c, 11) - 5;
    n->inflation = (uint16_t)OG_CLAMP(((int)n->inflation * 9 + OG_MAX(infl, 0)) / 10, 0, 2000);
    int strength = 600 + n->tech * 4 + n->stability * 3 + n->infrastructure * 2 - (int)n->inflation * 2;
    strength = OG_CLAMP(strength, 300, 2500);
    if (ci != 0) n->rate = (uint16_t)OG_CLAMP(((int)n->rate * 19 + strength) / 20, 200, 3000);

    if (n->ruler == CIV_NONE && c->day % 7 == (uint32_t)ci % 7) {
        /* Computer-run governments respond to their country's needs. */
        uint32_t cost = local(c, ci, 8000);
        if (n->treasury > cost * 10) {
            uint8_t *fields[] = {&n->education, &n->health, &n->infrastructure, &n->culture_level, &n->tech, &n->stability};
            int low = 0;
            for (int k = 1; k < 6; k++) if (*fields[k] < *fields[low]) low = k;
            n->treasury -= cost;
            *fields[low] = adj(*fields[low], 4);
        }
        if (n->debt && n->tax < 40) n->tax++;
        else if (!n->debt && n->approval < 40 && n->tax > 8) n->tax--;
        if (n->inflation > 80 && n->interest < 15) n->interest++;
        else if (n->inflation < 15 && n->interest > 1) n->interest--;
        bool at_war = false;
        for (int k = 0; k < OG_COUNTRIES; k++) if (n->relation[k] == CIV_REL_WAR) at_war = true;
        if (at_war && n->treasury > local(c, ci, 20000) && n->army < 100000) {
            n->treasury -= local(c, ci, 10000);
            n->army += 500;
        }
    }

    if (n->election_in) n->election_in--;
    if (!n->election_in) {
        n->election_in = 60;
        if (n->government != CIV_GOV_MONARCHY || n->candidate != CIV_NONE) {
            if (n->candidate < w->member_count) {
                CivPlayer *p = &c->players[n->candidate];
                int score = p->reputation / 2 + p->skills[CIV_SKILL_POLITICS] / 2 + (int)rnd(c, 40);
                if (score > n->approval) {
                    new_leader(w, ci);
                    n->ruler = n->candidate;
                    snprintf(n->leader, sizeof(n->leader), "%.23s", w->members[n->ruler].name);
                    clean(n->leader, sizeof(n->leader), "Leader");
                    p->job = CIV_JOB_OFFICIAL;
                    p->employer = CIV_NONE;
                    news(c, "%s was elected leader of %s.", n->leader, n->name);
                } else news(c, "%s lost the election in %s.", w->members[n->candidate].name, n->name);
                n->candidate = CIV_NONE;
            } else if (n->approval < 45) {
                new_leader(w, ci);
                news(c, "%s became the new leader of %s.", n->leader, n->name);
            }
        }
    }
    if (n->stability < 10 && rnd(c, 10) == 0) {
        new_leader(w, ci);
        n->government = (uint8_t)rnd(c, CIV_GOV_COUNT);
        n->stability = 45;
        news(c, "Revolution in %s: a new %s was formed.", n->name, og_civ_government(n->government));
    }
}

static void simulate_diplomacy(OgCiv *c) {
    for (int a = 0; a < OG_COUNTRIES; a++) {
        for (int b = a + 1; b < OG_COUNTRIES; b++) {
            CivCountry *x = &c->countries[a], *y = &c->countries[b];
            uint8_t r = x->relation[b];
            if (r == CIV_REL_WAR) {
                if (x->war_days[b] < 255) x->war_days[b]++;
                y->war_days[a] = x->war_days[b];
                uint32_t pa = x->army * (50 + x->tech) / 100 + x->stock[CIV_ARMS] / 10 + rnd(c, 1000);
                uint32_t pb = y->army * (50 + y->tech) / 100 + y->stock[CIV_ARMS] / 10 + rnd(c, 1000);
                pa += (uint32_t)(x->navy + x->airforce) * 20;
                pb += (uint32_t)(y->navy + y->airforce) * 20;
                uint32_t loss = OG_MIN(x->army, y->army) / 50 + 5;
                x->army = subm(x->army, pa > pb ? loss / 2 : loss);
                y->army = subm(y->army, pb > pa ? loss / 2 : loss);
                x->stock[CIV_ARMS] = subm(x->stock[CIV_ARMS], 20);
                y->stock[CIV_ARMS] = subm(y->stock[CIV_ARMS], 20);
                x->stability = adj(x->stability, rnd(c, 3) == 0 ? -1 : 0);
                y->stability = adj(y->stability, rnd(c, 3) == 0 ? -1 : 0);
                if (rnd(c, 8) == 0) capture_province(c, pa > pb ? a : b, pa > pb ? b : a);
                if (x->war_days[b] > 40 || x->army < 200 || y->army < 200) {
                    if (x->ruler == CIV_NONE || y->ruler == CIV_NONE) make_peace(c, a, b);
                }
                continue;
            }
            int drift = (int)rnd(c, 5) - 2 + (r >= CIV_REL_TRADE ? 1 : 0) - (rnd(c, 4) == 0 ? 1 : 0);
            x->opinion[b] = y->opinion[a] = adjo(x->opinion[b], drift);
            if (x->ruler != CIV_NONE || y->ruler != CIV_NONE) continue;
            int op = x->opinion[b];
            if (op < -60 && r == CIV_REL_NEUTRAL && rnd(c, 30) == 0) declare_war(c, a, b);
            else if (op > 40 && r == CIV_REL_NEUTRAL && rnd(c, 20) == 0) {
                set_relation(c, a, b, CIV_REL_TRADE);
                news(c, "%s and %s signed a trade pact.", x->name, y->name);
            } else if (op > 75 && r == CIV_REL_TRADE && rnd(c, 30) == 0) {
                set_relation(c, a, b, CIV_REL_ALLIANCE);
                news(c, "%s and %s formed an alliance.", x->name, y->name);
            } else if (op < 0 && r != CIV_REL_NEUTRAL) {
                set_relation(c, a, b, CIV_REL_NEUTRAL);
                news(c, "%s ended its agreement with %s.", x->name, y->name);
            }
        }
    }
}

static void play_match(OgCiv *c, int a, int b, int bonus_a) {
    CivTeam *x = &c->teams[a], *y = &c->teams[b];
    int ga = (int)rnd(c, 3) + ((int)x->rating + bonus_a + (int)rnd(c, 40) > (int)y->rating + 20);
    int gb = (int)rnd(c, 3) + ((int)y->rating + (int)rnd(c, 40) > (int)x->rating + bonus_a + 20);
    if (ga > gb) { x->wins++; y->losses++; }
    else if (gb > ga) { y->wins++; x->losses++; }
    else { x->draws++; y->draws++; }
    x->last_for = (uint8_t)ga; x->last_against = (uint8_t)gb; x->last_opponent = (uint8_t)b;
    y->last_for = (uint8_t)gb; y->last_against = (uint8_t)ga; y->last_opponent = (uint8_t)a;
    x->budget = addm(x->budget, 500 + (ga > gb ? 1000 : 0));
    y->budget = addm(y->budget, 500 + (gb > ga ? 1000 : 0));
}

static void simulate_sports(OgCiv *c) {
    if (c->day % 3) return;
    for (int i = 0; i < CIV_TEAMS; i++) {
        CivTeam *t = &c->teams[i];
        if (t->owner == CIV_NONE && t->budget > 40000 && t->rating < 90) { t->budget -= 5000; t->rating = adj(t->rating, 1); }
        if (t->rating > 85 && rnd(c, 10) == 0) t->rating--;
    }
    int start = (int)(c->day / 3 % CIV_TEAMS);
    for (int i = 0; i < 4; i++) play_match(c, (start + i) % CIV_TEAMS, (start + 4 + i) % CIV_TEAMS, 0);
    if (c->day % 60 == 0) {
        int best = 0;
        for (int i = 1; i < CIV_TEAMS; i++)
            if (c->teams[i].wins * 3 + c->teams[i].draws > c->teams[best].wins * 3 + c->teams[best].draws) best = i;
        c->champion = (uint8_t)best;
        if (c->teams[best].titles < 255) c->teams[best].titles++;
        news(c, "%s won the season %u championship.", c->teams[best].name, (unsigned)c->season);
        CivCountry *n = &c->countries[c->teams[best].country];
        n->culture_level = adj(n->culture_level, 5);
        n->approval = adj(n->approval, 5);
        for (int i = 0; i < CIV_TEAMS; i++) c->teams[i].wins = c->teams[i].losses = c->teams[i].draws = 0;
        c->season++;
    }
}

static void simulate_player(OgWorld *w, int i) {
    OgCiv *c = w->civ;
    CivPlayer *p = &c->players[i];
    CivCountry *home = &c->countries[p->citizenship];
    uint32_t pay = 0;
    int pay_country = p->citizenship;
    switch (p->job) {
    case CIV_JOB_WORKER:
        if (p->employer < CIV_COMPANIES && c->companies[p->employer].active) {
            CivCompany *k = &c->companies[p->employer];
            pay_country = k->country;
            pay = local(c, pay_country, k->wage * 3u + p->rank * 10u);
            k->cash = subm(k->cash, pay);
            if (rnd(c, 3) == 0) p->skills[CIV_SKILL_INDUSTRY] = adj(p->skills[CIV_SKILL_INDUSTRY], 1);
        } else { p->job = CIV_JOB_NONE; p->employer = CIV_NONE; }
        break;
    case CIV_JOB_SOLDIER:
        pay = local(c, pay_country, 40 + p->rank * 15u);
        home->treasury = subm(home->treasury, pay);
        break;
    case CIV_JOB_ATHLETE:
        if (p->team < CIV_TEAMS) {
            CivTeam *t = &c->teams[p->team];
            pay_country = t->country;
            pay = local(c, pay_country, 60 + p->skills[CIV_SKILL_SPORT]);
            t->budget = subm(t->budget, 60);
        } else p->job = CIV_JOB_NONE;
        break;
    case CIV_JOB_OFFICIAL:
        pay = local(c, pay_country, 150);
        home->treasury = subm(home->treasury, pay);
        break;
    default:
        if (p->job == CIV_JOB_NONE && (home->laws & CIV_LAW_WELFARE)) {
            pay = local(c, pay_country, 10);
            home->treasury = subm(home->treasury, pay);
        }
        break;
    }
    if (pay) {
        CivCountry *n = &c->countries[pay_country];
        uint32_t tax = pay * n->tax / 100;
        n->treasury = addm(n->treasury, tax);
        p->wallet[pay_country] = addm(p->wallet[pay_country], pay - tax);
    }
    p->savings = addm(p->savings, (uint64_t)p->savings * home->interest / 3000);
    if (p->loan) p->loan = addm(p->loan, (uint64_t)p->loan * (home->interest + 3u) / 3000 + 1);
    for (int h = 0; h < CIV_HOLDINGS; h++) {
        if (p->holding_company[h] >= CIV_COMPANIES) continue;
        CivCompany *k = &c->companies[p->holding_company[h]];
        uint32_t div = (uint32_t)((uint64_t)k->profit * p->holding_shares[h] / OG_MAX(1, k->shares) / 2);
        k->cash = subm(k->cash, div);
        p->wallet[k->country] = addm(p->wallet[k->country], div);
    }
    if (p->home < OG_COUNTRIES) {
        CivCountry *n = &c->countries[p->home];
        uint32_t upkeep = local(c, p->home, 5u * p->home_level);
        p->wallet[p->home] = subm(p->wallet[p->home], upkeep);
        n->treasury = addm(n->treasury, upkeep);
        p->health = adj(p->health, 2);
    }
    for (int t = 0; t < CIV_TEAMS; t++)
        if (c->teams[t].owner == i) {
            uint32_t share = c->teams[t].budget / 100;
            c->teams[t].budget -= share;
            int tc = c->teams[t].country;
            p->wallet[tc] = addm(p->wallet[tc], local(c, tc, share));
        }
    p->health = adj(p->health, 1);
    if (p->wanted && rnd(c, 3) == 0) p->wanted--;
    if (p->jail) p->jail--;
    p->cooldown = 0;
}

void og_civ_day(OgWorld *w) {
    OgCiv *c = w->civ;
    if (!c || !c->rng) return;
    og_civ_ensure_players(w);
    c->day++;
    for (int i = 0; i < OG_COUNTRIES; i++) {
        CivCountry *n = &c->countries[i];
        n->gdp = 0;
        if (rnd(c, 4) == 0) n->weather = (uint8_t)rnd(c, 6);
        if (n->festival) n->festival--;
        else if (rnd(c, 40) == 0) {
            n->festival = 3;
            n->culture_level = adj(n->culture_level, 2);
            news(c, "A cultural festival began in %s.", n->capital);
        }
        if (rnd(c, 120) == 0) {
            n->infrastructure = adj(n->infrastructure, -8);
            n->health = adj(n->health, -5);
            news(c, "A natural disaster struck %s.", n->name);
        }
    }
    for (int i = 0; i < CIV_COMPANIES; i++) if (c->companies[i].active) simulate_company(c, i);
    for (int i = 0; i < OG_COUNTRIES; i++) simulate_market(c, i);
    simulate_trade(c);
    for (int i = 0; i < OG_COUNTRIES; i++) simulate_government(w, i);
    simulate_diplomacy(c);
    simulate_sports(c);
    for (int i = 0; i < w->member_count; i++) simulate_player(w, i);
    more_day(w);
    extra_day(w);
    life_day(w);

    /* New independent companies replace failed ones. */
    if (rnd(c, 5) == 0) {
        int slot = free_company(c);
        int count = 0;
        for (int i = 0; i < CIV_COMPANIES; i++) count += c->companies[i].active;
        if (slot >= 0 && count < CIV_COMPANIES - 12) {
            int ci = (int)rnd(c, OG_COUNTRIES);
            int ind = (int)rnd(c, CIV_IND_COUNT);
            char word[12], name[CIV_NAME];
            proper(w->seed, ci, (int)rnd(c, 100000), word, sizeof(word));
            snprintf(name, sizeof(name), "%s %s", word, industries[ind].name);
            make_company(c, slot, ci, ind, CIV_NONE, name);
            c->companies[slot].cash = local(c, ci, industries[ind].cost);
        }
    }
}

/* ---------- Player actions ---------- */

#define NO(msg) do { *reason = (msg); return false; } while (0)

static bool spend(CivPlayer *p, int country, uint64_t amount) {
    if (amount > p->wallet[country]) return false;
    p->wallet[country] -= (uint32_t)amount;
    return true;
}

static void earn(CivPlayer *p, int country, uint64_t amount) {
    p->wallet[country] = addm(p->wallet[country], amount);
}

static CivCompany *owned(OgCiv *c, int actor, int idx) {
    if (idx < 0 || idx >= CIV_COMPANIES) return NULL;
    CivCompany *k = &c->companies[idx];
    return k->active && k->owner == actor ? k : NULL;
}

static bool at_site(const OgMember *m, int kind) {
    OgSite s;
    return og_site_near(m->x, m->z, 12, &s) && s.kind == kind;
}

static int enemy_of(const OgCiv *c, int country) {
    for (int i = 0; i < OG_COUNTRIES; i++)
        if (i != country && c->countries[country].relation[i] == CIV_REL_WAR) return i;
    return -1;
}

static void teleport(OgWorld *w, OgMember *m, int country) {
    double x, z;
    og_country_center(country, &x, &z);
    OgVec3 p = og_city_safe_position(w, (OgVec3){x + 12.4, OG_CITY_GROUND, z + 18.0});
    m->x = p.x; m->y = p.y; m->z = p.z;
}

static void skill(CivPlayer *p, int s, int d) { p->skills[s] = adj(p->skills[s], d); }

bool og_civ_apply(OgWorld *w, int actor, const CivAction *a, const char **reason) {
    OgCiv *c = w->civ;
    if (!c || !c->rng) NO("The world simulation is unavailable");
    og_civ_ensure_players(w);
    OgMember *m = &w->members[actor];
    CivPlayer *p = &c->players[actor];
    int here = og_civ_player_country(w, actor);
    CivCountry *n = &c->countries[here];
    CivCountry *home = &c->countries[p->citizenship];
    uint32_t amt = a->amount;
    if (amt > 10000000) NO("Amount is too large");
    if (p->jail && a->op != CIV_OP_PAY_FINE) NO("You are serving a jail sentence");

    switch (a->op) {
    case CIV_OP_JOIN:
        return true;
    case CIV_OP_DEPOSIT:
        if (!amt || amt > m->life.cash) NO("Not enough cash");
        m->life.cash -= amt;
        earn(p, here, local(c, here, amt));
        return true;
    case CIV_OP_WITHDRAW: {
        if (!amt || !spend(p, here, amt)) NO("Not enough local currency");
        uint32_t cash = (uint32_t)((uint64_t)amt * n->rate / 1000);
        if (m->life.cash + cash > 10000000) NO("Cash limit reached");
        m->life.cash += cash;
        return true;
    }
    case CIV_OP_EXCHANGE: {
        if (a->x < 0 || a->x >= OG_COUNTRIES || a->y < 0 || a->y >= OG_COUNTRIES || a->x == a->y)
            NO("Choose two different currencies");
        if (!amt || !spend(p, a->x, amt)) NO("Not enough currency");
        uint32_t got = og_civ_convert(c, a->x, a->y, amt);
        earn(p, a->y, got - got / 50);
        return true;
    }
    case CIV_OP_BUY: {
        if (a->x < 0 || a->x >= CIV_GOODS || !amt) NO("Invalid purchase");
        if (p->goods[a->x] + amt > 5000) NO("You cannot carry that much");
        if (n->stock[a->x] < amt) NO("The market does not have that much stock");
        uint64_t cost = (uint64_t)og_civ_price(c, here, a->x) * amt;
        if (!spend(p, here, cost)) NO("Not enough local currency");
        n->stock[a->x] -= amt;
        p->goods[a->x] = (uint16_t)(p->goods[a->x] + amt);
        n->price[a->x] = (uint16_t)OG_MIN(60000u, (uint32_t)n->price[a->x] + amt / 50);
        skill(p, CIV_SKILL_TRADE, 1);
        return true;
    }
    case CIV_OP_SELL: {
        if (a->x < 0 || a->x >= CIV_GOODS || !amt || p->goods[a->x] < amt) NO("You do not have those goods");
        uint64_t value = (uint64_t)og_civ_price(c, here, a->x) * amt * (85 + p->skills[CIV_SKILL_TRADE] / 10) / 100;
        p->goods[a->x] = (uint16_t)(p->goods[a->x] - amt);
        n->stock[a->x] = OG_MIN(STOCK_MAX, n->stock[a->x] + amt);
        earn(p, here, value);
        skill(p, CIV_SKILL_TRADE, 1);
        return true;
    }
    case CIV_OP_TAKE_JOB:
        if (a->x < 0 || a->x >= CIV_COMPANIES || !c->companies[a->x].active) NO("Unknown company");
        if (p->job == CIV_JOB_OFFICIAL) NO("Resign from office first");
        p->job = CIV_JOB_WORKER;
        p->employer = (uint8_t)a->x;
        p->rank = 0;
        return true;
    case CIV_OP_QUIT:
        if (p->job == CIV_JOB_OFFICIAL) NO("Resign from office instead");
        p->job = CIV_JOB_NONE;
        p->employer = CIV_NONE;
        p->rank = 0;
        return true;
    case CIV_OP_WORK: {
        if (p->job == CIV_JOB_NONE) NO("Take a job first");
        if (p->cooldown >= 5) NO("You have worked enough shifts today");
        if (m->life.energy < 10) NO("You are too tired to work");
        m->life.energy -= 10;
        p->cooldown++;
        int pc = p->employer < CIV_COMPANIES ? c->companies[p->employer].country : p->citizenship;
        earn(p, pc, local(c, pc, 25 + p->rank * 8u + p->education / 4u));
        skill(p, CIV_SKILL_INDUSTRY, 1);
        if (p->rank < 10 && rnd(c, 8) == 0) p->rank++;
        if (p->quest == 5 && p->quest_amount) p->quest_amount--;
        return true;
    }
    case CIV_OP_FOUND: {
        if (a->x < 0 || a->x >= CIV_IND_COUNT) NO("Unknown industry");
        int slot = free_company(c);
        if (slot < 0) NO("No room for another company");
        int mine = 0;
        for (int i = 0; i < CIV_COMPANIES; i++) mine += c->companies[i].active && c->companies[i].owner == actor;
        if (mine >= 5) NO("You can own at most five companies");
        uint32_t cost = local(c, here, industries[a->x].cost);
        if (!spend(p, here, cost)) NO("Not enough local currency to found this company");
        char name[CIV_NAME];
        if (a->text && a->text[0]) snprintf(name, sizeof(name), "%.23s", a->text);
        else snprintf(name, sizeof(name), "%.12s %s", m->name, industries[a->x].name);
        make_company(c, slot, here, a->x, (uint8_t)actor, name);
        c->companies[slot].cash = cost / 2;
        p->reputation = adj(p->reputation, 3);
        news(c, "%.20s founded %s.", m->name, name);
        return true;
    }
    case CIV_OP_INVEST: {
        CivCompany *k = owned(c, actor, a->x);
        if (!k) NO("You do not own that company");
        if (!amt || !spend(p, k->country, amt)) NO("Not enough currency");
        k->cash = addm(k->cash, amt);
        return true;
    }
    case CIV_OP_DIVIDEND: {
        CivCompany *k = owned(c, actor, a->x);
        if (!k) NO("You do not own that company");
        if (!amt || amt >= k->cash) NO("The company does not have that much cash");
        k->cash -= amt;
        earn(p, k->country, amt);
        return true;
    }
    case CIV_OP_HIRE: {
        CivCompany *k = owned(c, actor, a->x);
        if (!k) NO("You do not own that company");
        if (k->workers + 10 > 100 * k->level) NO("Upgrade the company to hire more workers");
        k->workers += 10;
        return true;
    }
    case CIV_OP_FIRE: {
        CivCompany *k = owned(c, actor, a->x);
        if (!k) NO("You do not own that company");
        if (k->workers <= 10) NO("The company needs at least ten workers");
        k->workers -= 10;
        k->morale = adj(k->morale, -5);
        return true;
    }
    case CIV_OP_WAGE: {
        CivCompany *k = owned(c, actor, a->x);
        if (!k) NO("You do not own that company");
        int wage = (int)k->wage + (a->y > 0 ? 2 : -2);
        if (wage < 4 || wage > 60) NO("Wages cannot change further");
        k->wage = (uint16_t)wage;
        k->morale = adj(k->morale, a->y > 0 ? 8 : -10);
        return true;
    }
    case CIV_OP_UPGRADE: {
        CivCompany *k = owned(c, actor, a->x);
        if (!k) NO("You do not own that company");
        if (k->level >= 5) NO("The company is fully upgraded");
        uint32_t cost = local(c, k->country, industries[k->industry].cost * (uint32_t)k->level);
        if (k->cash <= cost) NO("The company needs more cash to upgrade");
        k->cash -= cost;
        k->level++;
        return true;
    }
    case CIV_OP_LIST: {
        CivCompany *k = owned(c, actor, a->x);
        if (!k) NO("You do not own that company");
        if (k->listed) NO("The company is already listed");
        if (k->level < 2) NO("Upgrade the company before listing it");
        k->listed = 1;
        k->cash = addm(k->cash, (uint64_t)k->share_price * 200);
        news(c, "%s went public.", k->name);
        return true;
    }
    case CIV_OP_CLOSE: {
        CivCompany *k = owned(c, actor, a->x);
        if (!k) NO("You do not own that company");
        earn(p, k->country, k->cash);
        for (int i = 0; i < OG_MAX_MEMBERS; i++) {
            CivPlayer *q = &c->players[i];
            if (q->employer == a->x) { q->employer = CIV_NONE; q->job = CIV_JOB_NONE; }
            for (int h = 0; h < CIV_HOLDINGS; h++)
                if (q->holding_company[h] == a->x) { q->holding_company[h] = CIV_NONE; q->holding_shares[h] = 0; }
        }
        memset(k, 0, sizeof(*k));
        return true;
    }
    case CIV_OP_BUY_SHARES: {
        if (a->x < 0 || a->x >= CIV_COMPANIES || !amt) NO("Invalid company");
        CivCompany *k = &c->companies[a->x];
        if (!k->active || !k->listed) NO("That company is not listed");
        int slot = -1;
        uint32_t held = 0;
        for (int i = 0; i < OG_MAX_MEMBERS; i++)
            for (int h = 0; h < CIV_HOLDINGS; h++)
                if (c->players[i].active && c->players[i].holding_company[h] == a->x) held += c->players[i].holding_shares[h];
        if (held + amt > k->shares) NO("Not enough shares are available");
        for (int h = 0; h < CIV_HOLDINGS; h++) if (p->holding_company[h] == a->x) slot = h;
        if (slot < 0) for (int h = 0; h < CIV_HOLDINGS && slot < 0; h++) if (p->holding_company[h] == CIV_NONE) slot = h;
        if (slot < 0) NO("Your portfolio is full");
        uint64_t cost = (uint64_t)k->share_price * amt;
        if (!spend(p, k->country, cost)) NO("Not enough currency for those shares");
        p->holding_company[slot] = (uint8_t)a->x;
        p->holding_shares[slot] = (uint16_t)(p->holding_shares[slot] + amt);
        k->cash = addm(k->cash, cost / 2);
        return true;
    }
    case CIV_OP_SELL_SHARES: {
        for (int h = 0; h < CIV_HOLDINGS; h++) {
            if (p->holding_company[h] != a->x || a->x < 0 || a->x >= CIV_COMPANIES) continue;
            if (!amt || amt > p->holding_shares[h]) NO("You do not hold that many shares");
            CivCompany *k = &c->companies[a->x];
            earn(p, k->country, (uint64_t)k->share_price * amt);
            p->holding_shares[h] = (uint16_t)(p->holding_shares[h] - amt);
            if (!p->holding_shares[h]) p->holding_company[h] = CIV_NONE;
            return true;
        }
        NO("You do not hold those shares");
    }
    case CIV_OP_SAVE:
        if (!amt || !spend(p, p->citizenship, amt)) NO("Not enough home currency");
        p->savings = addm(p->savings, amt);
        return true;
    case CIV_OP_UNSAVE:
        if (!amt || amt > p->savings) NO("Not enough savings");
        p->savings -= amt;
        earn(p, p->citizenship, amt);
        return true;
    case CIV_OP_BORROW: {
        uint32_t limit = local(c, p->citizenship, 1000 + p->reputation * 100u + p->credit * 50u);
        if (!amt || (uint64_t)p->loan + amt > limit) NO("The bank will not lend you that much");
        p->loan += amt;
        earn(p, p->citizenship, amt);
        return true;
    }
    case CIV_OP_REPAY: {
        uint32_t pay = OG_MIN(amt, p->loan);
        if (!pay || !spend(p, p->citizenship, pay)) NO("Nothing to repay or not enough currency");
        p->loan -= pay;
        return true;
    }
    case CIV_OP_CITIZENSHIP: {
        if (here == p->citizenship) NO("You are already a citizen here");
        if (p->job == CIV_JOB_OFFICIAL) NO("Resign from office first");
        if (p->loan) NO("Repay your loan before emigrating");
        if (n->relation[p->citizenship] == CIV_REL_WAR) NO("This country is at war with yours");
        uint32_t fee = local(c, here, (n->laws & CIV_LAW_OPEN_BORDERS) ? 100 : 600);
        if (!spend(p, here, fee)) NO("Not enough local currency for citizenship");
        n->treasury = addm(n->treasury, fee);
        if (home->candidate == actor) home->candidate = CIV_NONE;
        earn(p, p->citizenship, p->savings);
        p->savings = 0;
        p->pension_fund = og_civ_convert(c, p->citizenship, here, p->pension_fund);
        p->office = 0;
        p->citizenship = (uint8_t)here;
        if (p->job == CIV_JOB_SOLDIER) p->job = CIV_JOB_NONE;
        return true;
    }
    case CIV_OP_CAMPAIGN:
        if (home->ruler == actor) NO("You already lead this country");
        if (home->candidate != CIV_NONE && home->candidate != actor) NO("Another player is already campaigning");
        if (p->reputation < 30) NO("You need at least 30 reputation to run for office");
        if (!spend(p, p->citizenship, local(c, p->citizenship, 500))) NO("Campaigning costs 500");
        home->candidate = (uint8_t)actor;
        skill(p, CIV_SKILL_POLITICS, 5);
        news(c, "%.20s is running for office in %s.", m->name, home->name);
        return true;
    case CIV_OP_REBEL: {
        if (home->ruler == actor) NO("You already lead this country");
        if (p->skills[CIV_SKILL_COMBAT] < 30 || p->reputation < 40) NO("You need 30 combat skill and 40 reputation");
        if (!spend(p, p->citizenship, local(c, p->citizenship, 2000))) NO("A rebellion costs 2000");
        int chance = 100 - home->stability + p->skills[CIV_SKILL_COMBAT] / 2;
        if ((int)rnd(c, 120) < chance) {
            new_leader(w, p->citizenship);
            home->ruler = (uint8_t)actor;
            snprintf(home->leader, sizeof(home->leader), "%.23s", m->name);
            clean(home->leader, sizeof(home->leader), "Leader");
            home->stability = 35;
            p->job = CIV_JOB_OFFICIAL;
            p->employer = CIV_NONE;
            news(c, "%s seized power in %s.", home->leader, home->name);
        } else {
            p->jail = 5;
            p->reputation = adj(p->reputation, -20);
            news(c, "A rebellion in %s was crushed.", home->name);
        }
        return true;
    }
    case CIV_OP_TAX: case CIV_OP_TARIFF: case CIV_OP_LAW: case CIV_OP_DIPLOMACY:
    case CIV_OP_RECRUIT: case CIV_OP_FUND: case CIV_OP_RESIGN: case CIV_OP_PRINT_MONEY: case CIV_OP_INTEREST: {
        if (home->ruler != actor) NO("Only the head of state can do that");
        int me = p->citizenship;
        switch (a->op) {
        case CIV_OP_TAX:
            if (amt > 60) NO("Tax must be between 0 and 60 percent");
            home->tax = (uint8_t)amt;
            return true;
        case CIV_OP_TARIFF:
            if (amt > 50) NO("Tariffs must be between 0 and 50 percent");
            home->tariff = (uint8_t)amt;
            return true;
        case CIV_OP_INTEREST:
            if (amt > 20) NO("Interest must be between 0 and 20 percent");
            home->interest = (uint8_t)amt;
            return true;
        case CIV_OP_LAW:
            if (a->x < 0 || a->x > 4) NO("Unknown law");
            home->laws ^= (uint8_t)(1u << a->x);
            return true;
        case CIV_OP_DIPLOMACY: {
            int o = a->x;
            if (o < 0 || o >= OG_COUNTRIES || o == me) NO("Choose another country");
            CivCountry *other = &c->countries[o];
            uint8_t cur = home->relation[o];
            switch (a->y) {
            case CIV_REL_WAR:
                if (cur == CIV_REL_WAR) NO("You are already at war");
                declare_war(c, me, o);
                return true;
            case CIV_REL_NEUTRAL:
                if (cur == CIV_REL_WAR) {
                    if (other->ruler != CIV_NONE && other->army > home->army * 2) NO("They refuse peace");
                    make_peace(c, me, o);
                } else set_relation(c, me, o, CIV_REL_NEUTRAL);
                return true;
            case CIV_REL_TRADE:
                if (cur == CIV_REL_WAR) NO("Make peace first");
                if (home->opinion[o] < 0) NO("Relations are too poor for a trade pact");
                set_relation(c, me, o, CIV_REL_TRADE);
                news(c, "%s and %s signed a trade pact.", home->name, other->name);
                return true;
            case CIV_REL_ALLIANCE:
                if (cur != CIV_REL_TRADE || home->opinion[o] < 40) NO("An alliance needs a trade pact and good relations");
                set_relation(c, me, o, CIV_REL_ALLIANCE);
                news(c, "%s and %s formed an alliance.", home->name, other->name);
                return true;
            case 4: {
                uint32_t gift = local(c, me, 5000);
                if (home->treasury < gift) NO("The treasury is empty");
                home->treasury -= gift;
                other->treasury = addm(other->treasury, og_civ_convert(c, me, o, gift));
                home->opinion[o] = other->opinion[me] = adjo(home->opinion[o], 10);
                return true;
            }
            default: NO("Unknown diplomatic action");
            }
        }
        case CIV_OP_RECRUIT: {
            uint32_t cost = local(c, me, 10000);
            if (home->treasury < cost) NO("The treasury cannot afford more troops");
            if (home->army >= 199000) NO("The army is at full strength");
            home->treasury -= cost;
            home->army += 500;
            return true;
        }
        case CIV_OP_FUND: {
            uint32_t cost = local(c, me, 8000);
            if (home->treasury < cost) NO("The treasury cannot afford this program");
            uint8_t *fields[] = {&home->education, &home->health, &home->infrastructure,
                                 &home->culture_level, &home->tech, &home->stability};
            if (a->x < 0 || a->x > 5) NO("Unknown program");
            home->treasury -= cost;
            *fields[a->x] = adj(*fields[a->x], 5);
            home->approval = adj(home->approval, 2);
            return true;
        }
        case CIV_OP_PRINT_MONEY:
            home->treasury = addm(home->treasury, local(c, me, 50000));
            home->inflation = (uint16_t)OG_MIN(2000, home->inflation + 80);
            if (me != 0) home->rate = (uint16_t)OG_MAX(200, home->rate * 9 / 10);
            news(c, "%s printed more money.", home->name);
            return true;
        default:
            new_leader(w, me);
            news(c, "%.20s resigned as leader of %s.", m->name, home->name);
            return true;
        }
    }
    case CIV_OP_ENLIST:
        if (p->job == CIV_JOB_OFFICIAL) NO("Resign from office first");
        p->job = CIV_JOB_SOLDIER;
        p->employer = CIV_NONE;
        p->rank = 0;
        home->army = OG_MIN(home->army + 1, 200000u);
        return true;
    case CIV_OP_FIGHT: {
        if (p->job != CIV_JOB_SOLDIER) NO("Enlist in the army first");
        int foe = enemy_of(c, p->citizenship);
        if (foe < 0) NO("Your country is not at war");
        if (p->health < 20) NO("You are too injured to fight");
        if (p->cooldown >= 5) NO("You have fought enough battles today");
        p->cooldown++;
        CivCountry *f = &c->countries[foe];
        int power = p->skills[CIV_SKILL_COMBAT] + home->tech / 2 + (int)rnd(c, 60) + (p->goods[CIV_ARMS] ? 15 : 0);
        if (p->goods[CIV_ARMS]) p->goods[CIV_ARMS]--;
        skill(p, CIV_SKILL_COMBAT, 2);
        if (power > f->tech / 2 + (int)rnd(c, 60)) {
            f->army = subm(f->army, 50 + p->rank * 20u);
            p->kills = (uint16_t)OG_MIN(60000, p->kills + 1);
            earn(p, p->citizenship, local(c, p->citizenship, 80));
            p->reputation = adj(p->reputation, 1);
            if (p->rank < 10 && rnd(c, 6) == 0) p->rank++;
            if (p->quest == 3 && p->quest_amount) p->quest_amount--;
            if (rnd(c, 15) == 0) capture_province(c, p->citizenship, foe);
        } else {
            p->health = adj(p->health, -25);
            home->army = subm(home->army, 20);
        }
        return true;
    }
    case CIV_OP_TRYOUT:
        if (a->x < 0 || a->x >= CIV_TEAMS) NO("Unknown team");
        if (p->job == CIV_JOB_OFFICIAL) NO("Resign from office first");
        if (p->skills[CIV_SKILL_SPORT] + 40 < c->teams[a->x].rating) NO("Train your athletics before trying out");
        p->job = CIV_JOB_ATHLETE;
        p->employer = CIV_NONE;
        p->team = (uint8_t)a->x;
        return true;
    case CIV_OP_MATCH: {
        if (p->cooldown >= 5) NO("You have played enough today");
        if (m->life.energy < 10) NO("You are too tired to play");
        m->life.energy -= 10;
        p->cooldown++;
        skill(p, CIV_SKILL_SPORT, at_site(m, OG_SITE_STADIUM) ? 4 : 2);
        if (p->job == CIV_JOB_ATHLETE && p->team < CIV_TEAMS) {
            int opp = (int)((p->team + 1 + rnd(c, CIV_TEAMS - 1)) % CIV_TEAMS);
            play_match(c, p->team, opp, p->skills[CIV_SKILL_SPORT] / 2);
            CivTeam *t = &c->teams[p->team];
            p->goals = (uint16_t)OG_MIN(60000, p->goals + t->last_for);
            if (p->quest == 4) p->quest_amount = (uint16_t)(p->quest_amount > t->last_for ? p->quest_amount - t->last_for : 0);
            if (t->last_for > t->last_against) {
                p->reputation = adj(p->reputation, 2);
                earn(p, t->country, local(c, t->country, 100));
            }
        }
        return true;
    }
    case CIV_OP_BUY_TEAM: {
        if (a->x < 0 || a->x >= CIV_TEAMS) NO("Unknown team");
        CivTeam *t = &c->teams[a->x];
        if (t->owner != CIV_NONE) NO("That team already has an owner");
        if (!spend(p, t->country, local(c, t->country, 20000))) NO("Not enough currency to buy this team");
        t->owner = (uint8_t)actor;
        news(c, "%.20s bought %s.", m->name, t->name);
        return true;
    }
    case CIV_OP_TRAIN_TEAM: {
        if (a->x < 0 || a->x >= CIV_TEAMS || c->teams[a->x].owner != actor) NO("You do not own that team");
        CivTeam *t = &c->teams[a->x];
        if (t->budget < 5000) NO("The team budget is too low");
        t->budget -= 5000;
        t->rating = adj(t->rating, 3);
        return true;
    }
    case CIV_OP_BET: {
        if (a->x < 0 || a->x >= CIV_TEAMS || !amt || amt > 10000) NO("Invalid bet");
        if (!spend(p, here, amt)) NO("Not enough local currency");
        CivTeam *t = &c->teams[a->x];
        int opp = (int)((a->x + 1 + rnd(c, CIV_TEAMS - 1)) % CIV_TEAMS);
        int mine = t->rating + (int)rnd(c, 50), theirs = c->teams[opp].rating + (int)rnd(c, 50);
        if (mine > theirs) earn(p, here, (uint64_t)amt * 19 / 10);
        return true;
    }
    case CIV_OP_LEARN:
        if (a->x < 0 || a->x >= OG_COUNTRIES) NO("Unknown language");
        if (p->languages[a->x] >= 100) NO("You already speak that language fluently");
        if (!spend(p, here, local(c, here, 40))) NO("Lessons cost 40");
        p->languages[a->x] = adj(p->languages[a->x], 20);
        return true;
    case CIV_OP_STUDY:
        if (p->education >= 100) NO("You have completed your education");
        if (!(n->laws & CIV_LAW_PUBLIC_SCHOOLS) && !spend(p, here, local(c, here, 80))) NO("Tuition costs 80");
        if (m->life.energy < 10) NO("You are too tired to study");
        m->life.energy -= 10;
        p->education = adj(p->education, 5);
        return true;
    case CIV_OP_SOCIALIZE:
        if (p->cooldown >= 5) NO("You have done enough today");
        p->cooldown++;
        if (p->friends < 200) p->friends++;
        p->reputation = adj(p->reputation, 1);
        p->languages[here] = adj(p->languages[here], 2);
        if (p->partner == CIV_NONE && p->friends > 15 && rnd(c, 20) == 0) {
            p->partner = (uint8_t)here;
            news(c, "%.20s found a partner in %s.", m->name, n->capital);
        }
        return true;
    case CIV_OP_FESTIVAL:
        if (!n->festival) NO("There is no festival here right now");
        if (p->cooldown >= 5) NO("You have done enough today");
        p->cooldown++;
        p->reputation = adj(p->reputation, 2);
        p->languages[here] = adj(p->languages[here], 5);
        m->life.energy = adj(m->life.energy, 10);
        return true;
    case CIV_OP_DONATE:
        if (!amt || !spend(p, here, amt)) NO("Not enough local currency");
        n->treasury = addm(n->treasury, amt);
        p->reputation = adj(p->reputation, (int)OG_MIN(10u, amt / 100 + 1));
        n->culture_level = adj(n->culture_level, 1);
        return true;
    case CIV_OP_BUY_HOME: {
        if (p->home != CIV_NONE && p->home != here) NO("Sell your current home first");
        if (p->home_level >= 5) NO("Your home is fully upgraded");
        if (!spend(p, here, local(c, here, 1500u * (p->home_level + 1u)))) NO("Not enough local currency for this home");
        p->home = (uint8_t)here;
        p->home_level++;
        p->reputation = adj(p->reputation, 2);
        return true;
    }
    case CIV_OP_SELL_HOME:
        if (p->home >= OG_COUNTRIES) NO("You do not own a home");
        earn(p, p->home, local(c, p->home, 1200u * p->home_level));
        p->home = CIV_NONE;
        p->home_level = 0;
        p->home_style = 0;
        return true;
    case CIV_OP_BUY_CAR: {
        if (a->x < 1 || a->x > 4) NO("Unknown car");
        if (a->x <= p->car_model) NO("You already own a car at least this good");
        if (!spend(p, here, local(c, here, 1000u << (a->x - 1)))) NO("Not enough local currency for this car");
        p->car_model = (uint8_t)a->x;
        return true;
    }
    case CIV_OP_TRAVEL: {
        if (a->x < 0 || a->x >= OG_COUNTRIES || a->x == here) NO("Choose another country");
        if (m->life.driving) NO("Exit the car first");
        CivCountry *d = &c->countries[a->x];
        if (d->relation[p->citizenship] == CIV_REL_WAR && p->job != CIV_JOB_SOLDIER) NO("Travel to that country is closed by war");
        if (p->citizenship2 != a->x + 1 && !spend(p, here, local(c, here, 50))) NO("A ticket costs 50 in local currency");
        teleport(w, m, a->x);
        if (p->quest == 2 && p->quest_target == a->x) p->quest_amount = 0;
        return true;
    }
    case CIV_OP_GATHER: {
        OgSite s;
        if (!og_site_near(m->x, m->z, 12, &s) || (s.kind != OG_SITE_FARM && s.kind != OG_SITE_MINE)) {
            bool found = false;
            for (int i = 0; i < CIV_BUILDS && !found; i++) {
                const CivBuild *b = &c->builds[i];
                if (b->active && b->owner == actor && (b->kind == 1 || b->kind == 3) && hypot(b->x - m->x, b->z - m->z) < 14) {
                    s.kind = b->kind == 1 ? OG_SITE_FARM : OG_SITE_MINE;
                    found = true;
                }
            }
            if (!found) NO("Go to a farm or a mine to gather resources");
        }
        if (m->life.energy < 5) NO("You are too tired");
        int g = s.kind == OG_SITE_FARM ? CIV_FOOD : (rnd(c, 3) ? CIV_ORE : CIV_FUEL);
        if (s.kind == OG_SITE_MINE && p->goods[g] > 4990) g = g == CIV_ORE ? CIV_FUEL : CIV_ORE;
        if (p->goods[g] > 4990) NO("You cannot carry more");
        m->life.energy -= 5;
        p->goods[g] = (uint16_t)(p->goods[g] + 3 + p->skills[CIV_SKILL_INDUSTRY] / 20);
        skill(p, CIV_SKILL_INDUSTRY, 1);
        return true;
    }
    case CIV_OP_CRAFT: {
        if (a->x < 0 || a->x >= CIV_IND_COUNT || industries[a->x].in_a < 0) NO("That cannot be manufactured");
        const Industry *ind = &industries[a->x];
        bool workshop = false;
        for (int i = 0; i < CIV_BUILDS; i++) {
            const CivBuild *b = &c->builds[i];
            if (b->active && b->kind == 5 && b->owner == actor && hypot(b->x - m->x, b->z - m->z) < 14) workshop = true;
        }
        if (!workshop && !at_site(m, OG_SITE_FACTORY)) NO("Go to a factory or your own workshop to manufacture goods");
        if (p->goods[ind->in_a] < 2 || (ind->in_b >= 0 && p->goods[ind->in_b] < 1)) NO("You are missing raw materials");
        if (p->goods[ind->output] >= 5000) NO("You cannot carry more");
        p->goods[ind->in_a] -= 2;
        if (ind->in_b >= 0) p->goods[ind->in_b]--;
        p->goods[ind->output]++;
        skill(p, CIV_SKILL_INDUSTRY, 1);
        return true;
    }
    case CIV_OP_STEAL: {
        if (p->cooldown >= 5) NO("Lay low for the rest of the day");
        p->cooldown++;
        if (rnd(c, 100) < 30u + p->wanted * 10u) {
            p->jail = 3;
            p->wanted = 0;
            p->reputation = adj(p->reputation, -10);
            news(c, "%.20s was arrested in %s.", m->name, n->capital);
        } else {
            earn(p, here, local(c, here, 50 + rnd(c, 150)));
            if (p->wanted < 5) p->wanted++;
            p->reputation = adj(p->reputation, -2);
        }
        return true;
    }
    case CIV_OP_PAY_FINE:
        if (!p->jail && !p->wanted) NO("You have no fines to pay");
        if (!spend(p, here, local(c, here, 200))) NO("The fine is 200 in local currency");
        n->treasury = addm(n->treasury, local(c, here, 200));
        p->jail = 0;
        p->wanted = 0;
        return true;
    case CIV_OP_HEAL:
        if (p->health >= 100) NO("You are already healthy");
        if (p->goods[CIV_MEDICINE]) p->goods[CIV_MEDICINE]--;
        else if (!spend(p, here, local(c, here, 40))) NO("Treatment costs 40");
        p->health = 100;
        return true;
    case CIV_OP_ORDER: {
        if (a->x < 0 || a->x >= CIV_GOODS || !amt || amt > p->goods[a->x] || a->y <= 0 || a->y > 60000)
            NO("Invalid market order");
        for (int i = 0; i < CIV_ORDERS; i++) {
            if (c->orders[i].active) continue;
            c->orders[i] = (CivOrder){1, (uint8_t)actor, (uint8_t)here, (uint8_t)a->x, (uint16_t)amt, (uint16_t)a->y};
            p->goods[a->x] = (uint16_t)(p->goods[a->x] - amt);
            return true;
        }
        NO("The market has too many open orders");
    }
    case CIV_OP_FILL: {
        if (a->x < 0 || a->x >= CIV_ORDERS || !c->orders[a->x].active) NO("That order is gone");
        CivOrder *o = &c->orders[a->x];
        if (o->seller == actor) NO("You cannot buy your own order");
        if (p->goods[o->good] + o->quantity > 5000) NO("You cannot carry that much");
        uint64_t cost = (uint64_t)o->price * o->quantity;
        if (!spend(p, o->country, cost)) NO("Not enough currency for this order");
        earn(&c->players[o->seller], o->country, cost);
        p->goods[o->good] = (uint16_t)(p->goods[o->good] + o->quantity);
        memset(o, 0, sizeof(*o));
        return true;
    }
    case CIV_OP_CANCEL_ORDER: {
        if (a->x < 0 || a->x >= CIV_ORDERS || !c->orders[a->x].active || c->orders[a->x].seller != actor)
            NO("That is not your order");
        CivOrder *o = &c->orders[a->x];
        p->goods[o->good] = (uint16_t)OG_MIN(5000, p->goods[o->good] + o->quantity);
        memset(o, 0, sizeof(*o));
        return true;
    }
    case CIV_OP_PAY_PLAYER:
        if (a->target < 0 || a->target >= w->member_count || a->target == actor) NO("Choose another player");
        if (!amt || !spend(p, here, amt)) NO("Not enough local currency");
        earn(&c->players[a->target], here, amt);
        return true;
    case CIV_OP_QUEST:
        if (p->quest) NO("Finish your current contract first");
        p->quest = (uint8_t)(1 + rnd(c, 7));
        if (p->quest == 3 && p->job != CIV_JOB_SOLDIER) p->quest = 1;
        if (p->quest == 4 && p->job != CIV_JOB_ATHLETE) p->quest = 2;
        if (p->quest == 5 && p->job == CIV_JOB_NONE) p->quest = 1;
        switch (p->quest) {
        case 6:
            p->quest_target = (uint8_t)((here + 1 + rnd(c, OG_COUNTRIES - 1)) % OG_COUNTRIES);
            p->quest_amount = (uint16_t)OG_MIN(100, p->languages[p->quest_target] + 20);
            if (p->languages[p->quest_target] >= 100) { p->quest = 7; p->quest_target = 0; p->quest_amount = 1; }
            break;
        case 7: p->quest_target = 0; p->quest_amount = 1; break;
        case 1: p->quest_target = (uint8_t)rnd(c, 4); p->quest_amount = (uint16_t)(10 + rnd(c, 20)); break;
        case 2: p->quest_target = (uint8_t)((here + 1 + rnd(c, OG_COUNTRIES - 1)) % OG_COUNTRIES); p->quest_amount = 1; break;
        default: p->quest_target = 0; p->quest_amount = 3; break;
        }
        p->quest_reward = 150 + rnd(c, 250) + OG_MIN((uint32_t)p->contracts, 50u) * 5u;
        return true;
    case CIV_OP_QUEST_DONE:
        if (!p->quest) NO("You have no contract");
        if (p->quest == 1) {
            if (p->goods[p->quest_target] < p->quest_amount) NO("You do not have the requested goods");
            p->goods[p->quest_target] = (uint16_t)(p->goods[p->quest_target] - p->quest_amount);
        } else if (p->quest == 2) {
            if (p->quest_amount && here != p->quest_target) NO("Travel to the requested country");
        } else if (p->quest == 6) {
            if (p->languages[p->quest_target] < p->quest_amount) NO("Keep studying that language");
        } else if (p->quest_amount) NO("The contract is not finished yet");
        earn(p, here, local(c, here, p->quest_reward));
        p->reputation = adj(p->reputation, 3);
        if (p->achievements < 60000) p->achievements++;
        p->contracts = p->achievements;
        p->quest = 0;
        return true;
    case CIV_OP_QUEST_DROP:
        p->quest = 0;
        return true;
    default:
        return more_apply(w, actor, a, reason);
    }
}

/* ---------- Validation and serialization ---------- */

static bool member_ref(uint8_t v, int members) { return v == CIV_NONE || v < members; }
static bool name_ok(const char *s) { return og_text_valid(s, CIV_NAME, false); }

bool og_civ_validate(const OgCiv *c, int members) {
    if (!c->rng || c->news_count > CIV_NEWS || (c->champion != CIV_NONE && c->champion >= CIV_TEAMS)) return false;
    for (int i = 0; i < OG_COUNTRIES; i++) {
        const CivCountry *n = &c->countries[i];
        if (!name_ok(n->name) || !name_ok(n->capital) || !name_ok(n->currency) || !name_ok(n->language) ||
            !name_ok(n->culture) || !name_ok(n->leader) || !og_text_valid(n->code, sizeof(n->code), false)) return false;
        if (n->government >= CIV_GOV_COUNT || !member_ref(n->ruler, members) || !member_ref(n->candidate, members) ||
            n->tax > 100 || n->tariff > 100 || (n->laws & ~CIV_LAW_ALL) || n->controller >= OG_COUNTRIES ||
            n->rate < 100 || n->rate > 5000 || n->weather > 5 || n->interest > 100) return false;
        const uint8_t pct[] = {n->stability, n->approval, n->education, n->health, n->culture_level,
                               n->tech, n->infrastructure, n->crime};
        for (size_t k = 0; k < sizeof(pct); k++) if (pct[k] > 100) return false;
        for (int k = 0; k < CIV_PROVINCES; k++) if (n->provinces[k] >= OG_COUNTRIES) return false;
        for (int g = 0; g < CIV_GOODS; g++) if (n->stock[g] > STOCK_MAX || !n->price[g]) return false;
        for (int j = 0; j < OG_COUNTRIES; j++) if (n->relation[j] > CIV_REL_WAR) return false;
        if (n->population > 50000000 || n->army > 200000 || n->treasury > MONEY_MAX || n->debt > MONEY_MAX) return false;
    }
    for (int i = 0; i < CIV_COMPANIES; i++) {
        const CivCompany *k = &c->companies[i];
        if (k->active > 1) return false;
        if (!k->active) continue;
        if (!name_ok(k->name) || k->country >= OG_COUNTRIES || k->industry >= CIV_IND_COUNT ||
            !member_ref(k->owner, members) || k->level < 1 || k->level > 5 || k->listed > 1 ||
            k->morale > 100 || !k->shares || k->cash > MONEY_MAX) return false;
    }
    for (int i = 0; i < CIV_TEAMS; i++) {
        const CivTeam *t = &c->teams[i];
        if (!name_ok(t->name) || t->country >= OG_COUNTRIES || !member_ref(t->owner, members) || t->rating > 100 ||
            (t->last_opponent != CIV_NONE && t->last_opponent >= CIV_TEAMS)) return false;
    }
    for (int i = 0; i < OG_MAX_MEMBERS; i++) {
        const CivPlayer *p = &c->players[i];
        if (p->active > 1) return false;
        if (!p->active) continue;
        if (i >= members || p->citizenship >= OG_COUNTRIES || p->job >= CIV_JOB_COUNT ||
            (p->employer != CIV_NONE && p->employer >= CIV_COMPANIES) ||
            (p->home != CIV_NONE && p->home >= OG_COUNTRIES) || (p->team != CIV_NONE && p->team >= CIV_TEAMS) ||
            (p->partner != CIV_NONE && p->partner >= OG_COUNTRIES) || p->car_model > 4 || p->home_level > 5 ||
            p->quest > 7 || p->health > 100 || p->reputation > 100 || p->education > 100) return false;
        if (p->quest == 1 && p->quest_target >= CIV_GOODS) return false;
        if ((p->quest == 2 || p->quest == 6) && p->quest_target >= OG_COUNTRIES) return false;
        for (int s = 0; s < CIV_SKILLS; s++) if (p->skills[s] > 100) return false;
        for (int j = 0; j < OG_COUNTRIES; j++) if (p->languages[j] > 100 || p->wallet[j] > MONEY_MAX) return false;
        for (int g = 0; g < CIV_GOODS; g++) if (p->goods[g] > 5000) return false;
        for (int h = 0; h < CIV_HOLDINGS; h++)
            if (p->holding_company[h] != CIV_NONE &&
                (p->holding_company[h] >= CIV_COMPANIES || !c->companies[p->holding_company[h]].active)) return false;
    }
    for (int i = 0; i < CIV_ORDERS; i++) {
        const CivOrder *o = &c->orders[i];
        if (o->active > 1) return false;
        if (o->active && (o->seller >= members || o->country >= OG_COUNTRIES || o->good >= CIV_GOODS ||
                          !o->quantity || o->quantity > 5000)) return false;
    }
    for (int i = 0; i < c->news_count; i++)
        if (!og_text_valid(c->news[i].text, sizeof(c->news[i].text), true)) return false;
    return more_validate(c, members) && extra_validate(c, members) && life_validate(c, members);
}

/* One field list drives both encoding and decoding. */

static void s8(Ser *s, uint8_t *v) { if (s->w) og_put_u8(s->w, *v); else *v = og_get_u8(s->r); }
static void s16(Ser *s, uint16_t *v) { if (s->w) og_put_u16(s->w, *v); else *v = og_get_u16(s->r); }
static void s32(Ser *s, uint32_t *v) { if (s->w) og_put_u32(s->w, *v); else *v = og_get_u32(s->r); }
static void s64(Ser *s, uint64_t *v) { if (s->w) og_put_u64(s->w, *v); else *v = og_get_u64(s->r); }
static void sstr(Ser *s, char *v, size_t cap) { if (s->w) og_put_str(s->w, v); else og_get_str(s->r, v, cap); }
static void sbytes(Ser *s, void *v, size_t n) { if (s->w) og_put(s->w, v, n); else og_get(s->r, v, n); }

static void serialize(Ser *s, OgCiv *c) {
    uint8_t version = 4;
    s8(s, &version);
    if ((version < 1 || version > 4) && s->r) { s->r->ok = false; return; }
    s32(s, &c->day); s64(s, &c->rng); s16(s, &c->season); s8(s, &c->champion); s8(s, &c->news_count);
    for (int i = 0; i < OG_COUNTRIES; i++) {
        CivCountry *n = &c->countries[i];
        sstr(s, n->name, CIV_NAME); sstr(s, n->capital, CIV_NAME); sstr(s, n->currency, CIV_NAME);
        sstr(s, n->code, sizeof(n->code)); sstr(s, n->language, CIV_NAME); sstr(s, n->culture, CIV_NAME);
        sstr(s, n->leader, CIV_NAME);
        uint8_t *b[] = {&n->government, &n->ruler, &n->candidate, &n->tax, &n->tariff, &n->laws, &n->stability,
                        &n->approval, &n->education, &n->health, &n->culture_level, &n->tech, &n->infrastructure,
                        &n->crime, &n->interest, &n->controller, &n->festival, &n->weather};
        for (size_t k = 0; k < OG_ARRAY_LEN(b); k++) s8(s, b[k]);
        sbytes(s, n->provinces, CIV_PROVINCES);
        s32(s, &n->population); s32(s, &n->treasury); s32(s, &n->debt); s32(s, &n->army); s32(s, &n->gdp);
        s16(s, &n->rate); s16(s, &n->inflation); s16(s, &n->unemployment); s16(s, &n->election_in);
        for (int g = 0; g < CIV_GOODS; g++) { s32(s, &n->stock[g]); s16(s, &n->price[g]); }
        sbytes(s, n->relation, OG_COUNTRIES);
        sbytes(s, n->opinion, OG_COUNTRIES);
        sbytes(s, n->war_days, OG_COUNTRIES);
    }
    for (int i = 0; i < CIV_COMPANIES; i++) {
        CivCompany *k = &c->companies[i];
        s8(s, &k->active);
        if (!k->active) continue;
        sstr(s, k->name, CIV_NAME);
        s8(s, &k->country); s8(s, &k->industry); s8(s, &k->owner); s8(s, &k->level); s8(s, &k->listed);
        s16(s, &k->workers); s16(s, &k->wage); s32(s, &k->cash); s32(s, &k->revenue); s32(s, &k->profit);
        s16(s, &k->share_price); s16(s, &k->shares); s16(s, &k->output); s8(s, &k->morale); s8(s, &k->age);
    }
    for (int i = 0; i < CIV_TEAMS; i++) {
        CivTeam *t = &c->teams[i];
        sstr(s, t->name, CIV_NAME);
        s8(s, &t->country); s8(s, &t->owner); s8(s, &t->rating); s8(s, &t->wins); s8(s, &t->losses);
        s8(s, &t->draws); s8(s, &t->titles); s32(s, &t->budget);
        s8(s, &t->last_for); s8(s, &t->last_against); s8(s, &t->last_opponent);
    }
    for (int i = 0; i < OG_MAX_MEMBERS; i++) {
        CivPlayer *p = &c->players[i];
        s8(s, &p->active);
        if (!p->active) continue;
        uint8_t *b[] = {&p->citizenship, &p->job, &p->employer, &p->rank, &p->reputation, &p->health, &p->wanted,
                        &p->home, &p->home_level, &p->car_model, &p->team, &p->partner, &p->friends, &p->education,
                        &p->quest, &p->quest_target, &p->jail};
        for (size_t k = 0; k < OG_ARRAY_LEN(b); k++) s8(s, b[k]);
        sbytes(s, p->skills, CIV_SKILLS);
        sbytes(s, p->languages, OG_COUNTRIES);
        for (int j = 0; j < OG_COUNTRIES; j++) s32(s, &p->wallet[j]);
        s32(s, &p->savings); s32(s, &p->loan);
        for (int g = 0; g < CIV_GOODS; g++) s16(s, &p->goods[g]);
        for (int h = 0; h < CIV_HOLDINGS; h++) { s8(s, &p->holding_company[h]); s16(s, &p->holding_shares[h]); }
        s16(s, &p->cooldown); s16(s, &p->kills); s16(s, &p->goals); s16(s, &p->achievements);
        s16(s, &p->quest_amount); s32(s, &p->quest_reward);
    }
    for (int i = 0; i < CIV_ORDERS; i++) {
        CivOrder *o = &c->orders[i];
        s8(s, &o->active);
        if (!o->active) continue;
        s8(s, &o->seller); s8(s, &o->country); s8(s, &o->good); s16(s, &o->quantity); s16(s, &o->price);
    }
    for (int i = 0; i < c->news_count && i < CIV_NEWS; i++) {
        s32(s, &c->news[i].day);
        sstr(s, c->news[i].text, sizeof(c->news[i].text));
    }
    if (version >= 2) more_serialize(s, c);
    else if (s->r->ok) {
        more_init(c);
        for (int i = 0; i < OG_MAX_MEMBERS; i++) if (c->players[i].active) more_player_init(&c->players[i]);
    }
    if (version >= 3) extra_serialize(s, c);
    else if (s->r->ok) {
        extra_init(c, c->rng);
        for (int i = 0; i < OG_MAX_MEMBERS; i++) if (c->players[i].active) extra_player_init(&c->players[i]);
    }
    if (version >= 4) life_serialize(s, c);
    else if (s->r->ok) life_init(c);
}

void og_civ_encode(const OgCiv *c, OgWriter *w) {
    Ser s = {w, NULL};
    serialize(&s, (OgCiv *)c);
}

bool og_civ_decode(OgCiv *c, OgReader *r) {
    memset(c, 0, sizeof(*c));
    Ser s = {NULL, r};
    serialize(&s, c);
    return r->ok;
}

#include "civ_more.inc"
#include "civ_extra.inc"
#include "civ_life.inc"
