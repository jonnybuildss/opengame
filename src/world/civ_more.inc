/* Additional careers, organizations, property, family and civic life. */

const char *og_civ_property(int k) {
    static const char *const n[] = {"Apartment", "Townhouse", "Storefront", "Office floor", "Warehouse", "Hotel"};
    return k >= 0 && k < 6 ? n[k] : "Property";
}
uint32_t og_civ_property_cost(int k) {
    static const uint32_t n[] = {2000, 3500, 5000, 8000, 6000, 15000};
    return k >= 0 && k < 6 ? n[k] : 0;
}
const char *og_civ_guild_kind(int k) {
    static const char *const n[] = {"Trade union", "Political party", "Charity", "Sports club", "Mercenary band", "Arts society"};
    return k >= 0 && k < 6 ? n[k] : "Organization";
}
const char *og_civ_wonder(int k) {
    static const char *const n[] = {"Grand library", "National hospital", "High-speed rail", "Opera house",
                                    "Space center", "Great monument"};
    return k >= 0 && k < CIV_WONDERS ? n[k] : "Wonder";
}
const char *og_civ_milestone(int k) {
    static const char *const n[CIV_MILESTONES] = {
        "First paycheck", "Entrepreneur", "Homeowner", "Investor", "World traveler", "Polyglot",
        "Veteran", "Champion", "Head of state", "Millionaire", "Family", "Landlord",
        "Graduate", "Celebrity", "Contractor", "Organization leader"
    };
    return k >= 0 && k < CIV_MILESTONES ? n[k] : "Milestone";
}
const char *og_civ_religion(int k) {
    static const char *const n[] = {"Sun faith", "River spirits", "Ancestor rites", "Star church", "Secular", "Mountain creed"};
    return k >= 0 && k < 6 ? n[k] : "Faith";
}
const char *og_civ_season(uint32_t day) {
    static const char *const n[] = {"Spring", "Summer", "Autumn", "Winter"};
    return n[(day / 30) % 4];
}
const char *og_civ_pet(int k) {
    static const char *const n[] = {"None", "Dog", "Cat", "Horse"};
    return k >= 0 && k < 4 ? n[k] : "None";
}
const char *og_civ_outfit(int k) {
    static const char *const n[] = {"Casual", "Business suit", "Sportswear", "Uniform", "Formal wear"};
    return k >= 0 && k < 5 ? n[k] : "Casual";
}
typedef struct { const char *name; uint8_t timber, steel; float half, height; int8_t good; uint8_t yield; } BuildKind;
static const BuildKind build_kinds[CIV_BUILD_KINDS] = {
    {"Cabin", 20, 0, 3, 4, -1, 0},
    {"Farmhouse", 30, 5, 5, 5, CIV_FOOD, 4},
    {"Sawmill", 40, 10, 5, 6, CIV_TIMBER, 4},
    {"Quarry", 30, 15, 6, 3, CIV_ORE, 3},
    {"Wind turbine", 10, 30, 2, 18, CIV_FUEL, 3},
    {"Workshop", 40, 25, 6, 6, CIV_STEEL, 2},
    {"Clinic", 40, 20, 5, 5, CIV_MEDICINE, 1},
    {"Watchtower", 25, 15, 2, 12, -1, 0}
};
const char *og_civ_build(int k) { return k >= 0 && k < CIV_BUILD_KINDS ? build_kinds[k].name : "Building"; }
void og_civ_build_cost(int k, int *timber, int *steel) {
    k = OG_CLAMP(k, 0, CIV_BUILD_KINDS - 1);
    *timber = build_kinds[k].timber; *steel = build_kinds[k].steel;
}
float og_civ_build_half(int k) { return build_kinds[OG_CLAMP(k, 0, CIV_BUILD_KINDS - 1)].half; }
float og_civ_build_height(int k) { return build_kinds[OG_CLAMP(k, 0, CIV_BUILD_KINDS - 1)].height; }

uint32_t og_civ_local(const OgCiv *c, int country, uint32_t base) { return local(c, country, base); }

static void more_init(OgCiv *c) {
    c->cycle = 50;
    for (int i = 0; i < OG_COUNTRIES; i++) {
        CivCountry *n = &c->countries[i];
        n->pollution = (uint8_t)(10 + rnd(c, 30));
        n->tourism = (uint8_t)(20 + rnd(c, 40));
        n->corruption = (uint8_t)(5 + rnd(c, 35));
        n->happiness = (uint8_t)(40 + rnd(c, 30));
        n->religion = (uint8_t)rnd(c, 6);
        for (int h = 0; h < CIV_HISTORY; h++) n->price_history[h] = n->price[CIV_FOOD];
    }
}

static void more_player_init(CivPlayer *p) {
    p->guild = CIV_NONE;
    p->happiness = 60;
    p->fitness = 40;
    p->age = 20;
    p->visited = 1;
}

static void milestone(OgWorld *w, int i, int k) {
    CivPlayer *p = &w->civ->players[i];
    if (p->milestones & (1u << k)) return;
    p->milestones |= (uint16_t)(1u << k);
    p->fame = adj(p->fame, 2);
    news(w->civ, "%.20s earned the milestone %s.", w->members[i].name, og_civ_milestone(k));
}

static int bits(uint16_t v) { int n = 0; while (v) { n += v & 1; v >>= 1; } return n; }

static void more_day(OgWorld *w) {
    OgCiv *c = w->civ;
    int season = (int)((c->day / 30) % 4);
    c->cycle = (uint8_t)OG_CLAMP((int)c->cycle + (int)rnd(c, 7) - 3 + (c->cycle > 70 ? -1 : c->cycle < 30 ? 1 : 0), 0, 100);
    if (c->day % 30 == 0) news(c, "%s has arrived across the world.", og_civ_season(c->day));
    if (rnd(c, 15) == 0) {
        int i = (int)rnd(c, OG_COUNTRIES);
        CivCountry *n = &c->countries[i];
        switch (rnd(c, 8)) {
        case 0:
            c->cycle = adj(c->cycle, -20);
            news(c, "Markets crashed after a panic in %s.", n->capital);
            break;
        case 1:
            c->cycle = adj(c->cycle, 20);
            news(c, "Investors are optimistic about %s.", n->name);
            break;
        case 2:
            n->stock[CIV_ORE] = OG_MIN(STOCK_MAX, n->stock[CIV_ORE] + 5000);
            news(c, "A rich ore deposit was found in %s.", n->name);
            break;
        case 3:
            n->tech = adj(n->tech, 4);
            news(c, "Scientists in %s announced a breakthrough.", n->name);
            break;
        case 4:
            n->stability = adj(n->stability, -8);
            news(c, "Protests filled the streets of %s.", n->capital);
            break;
        case 5:
            n->culture_level = adj(n->culture_level, 4);
            news(c, "A celebrated artist emerged from %s.", n->capital);
            break;
        case 6:
            n->stock[CIV_FOOD] /= 2;
            news(c, "A crop blight hit farms in %s.", n->name);
            break;
        default:
            for (int j = 0; j < OG_COUNTRIES; j++)
                if (j != i && n->relation[j] != CIV_REL_WAR)
                    n->opinion[j] = c->countries[j].opinion[i] = adjo(n->opinion[j], 8);
            news(c, "%s hosted an international peace summit.", n->capital);
            break;
        }
    }

    for (int i = 0; i < OG_COUNTRIES; i++) {
        CivCountry *n = &c->countries[i];
        memmove(&n->price_history[1], &n->price_history[0], sizeof(uint16_t) * (CIV_HISTORY - 1));
        n->price_history[0] = n->price[CIV_FOOD];
        if (season == 3 && n->weather == 4) n->weather = 5;
        if (season == 1 && n->weather == 5) n->weather = 4;
        if (season == 2) n->stock[CIV_FOOD] = OG_MIN(STOCK_MAX, n->stock[CIV_FOOD] + 40);
        if (season == 3) n->stock[CIV_FUEL] = subm(n->stock[CIV_FUEL], 30);

        int factories = 0;
        for (int k = 0; k < CIV_COMPANIES; k++) {
            CivCompany *co = &c->companies[k];
            if (co->active && co->country == i && co->industry >= CIV_IND_MINING && co->industry <= CIV_IND_DEFENSE) factories++;
        }
        if (c->day % 3 == 0) n->pollution = adj(n->pollution, factories > 3 ? 1 : -1);
        if (n->pollution > 60 && rnd(c, 4) == 0) n->health = adj(n->health, -1);

        int tour = n->culture_level / 2 + n->stability / 3 + bits(n->wonders) * 8 - n->crime / 3;
        n->tourism = adj(n->tourism, tour > n->tourism ? 1 : tour < n->tourism ? -1 : 0);
        n->treasury = addm(n->treasury, local(c, i, n->tourism * 20u));

        if (rnd(c, 10) == 0) n->corruption = adj(n->corruption, n->education > 60 ? -1 : 1);
        n->treasury = subm(n->treasury, (uint64_t)n->treasury * n->corruption / 20000);

        int happy = 30 + n->health / 4 + n->culture_level / 4 + n->infrastructure / 5 - n->corruption / 3 - n->unemployment / 8;
        n->happiness = adj(n->happiness, happy > n->happiness ? 1 : happy < n->happiness ? -1 : 0);

        if (n->epidemic) {
            n->epidemic--;
            n->health = adj(n->health, -2);
            n->stock[CIV_MEDICINE] = subm(n->stock[CIV_MEDICINE], 100);
            if (n->population > 20000) n->population -= n->population / 4000;
        } else if (n->health < 50 && rnd(c, 150) == 0) {
            n->epidemic = 8;
            news(c, "An epidemic broke out in %s.", n->name);
        }

        if (n->wonder) {
            uint32_t cost = local(c, i, 3000);
            if (n->treasury >= cost) {
                n->treasury -= cost;
                n->wonder_progress++;
                if (n->wonder_progress >= 20) {
                    int k = n->wonder - 1;
                    n->wonders |= (uint8_t)(1u << k);
                    uint8_t *fields[] = {&n->education, &n->health, &n->infrastructure, &n->culture_level, &n->tech, &n->stability};
                    *fields[k] = adj(*fields[k], 20);
                    news(c, "%s completed the %s.", n->name, og_civ_wonder(k));
                    n->wonder = 0;
                    n->wonder_progress = 0;
                }
            }
        } else if (n->ruler == CIV_NONE && n->treasury > local(c, i, 400000) && rnd(c, 60) == 0) {
            int k = (int)rnd(c, CIV_WONDERS);
            if (!(n->wonders & (1u << k))) { n->wonder = (uint8_t)(k + 1); n->wonder_progress = 0; }
        }

        /* Migration toward happier countries with open borders. */
        int to = (int)rnd(c, OG_COUNTRIES);
        CivCountry *o = &c->countries[to];
        if (to != i && o->happiness > n->happiness + 15 && (o->laws & CIV_LAW_OPEN_BORDERS) && n->population > 50000) {
            uint32_t movers = n->population / 2000;
            n->population -= movers;
            o->population = OG_MIN(o->population + movers, 50000000u);
        }
    }

    for (int k = 0; k < CIV_COMPANIES; k++) {
        CivCompany *co = &c->companies[k];
        if (!co->active) continue;
        CivCountry *n = &c->countries[co->country];
        if (co->strike) {
            co->strike--;
            co->cash = subm(co->cash, co->profit);
            co->profit = 0;
            continue;
        }
        if (co->morale < 25 && rnd(c, 10) == 0) {
            co->strike = 3;
            co->morale = adj(co->morale, 15);
            news(c, "Workers at %s went on strike.", co->name);
        }
        uint32_t bonus = (uint32_t)((uint64_t)co->revenue * (co->research + co->brand) / 1000);
        co->cash = addm(co->cash, bonus);
        if (c->cycle < 30) co->cash = subm(co->cash, co->revenue / 20);
        if (c->cycle > 70) co->cash = addm(co->cash, co->revenue / 20);
        if (co->brand && c->day % 5 == 0) co->brand--;
        int out = industries[co->industry].output;
        if (co->export_to && out >= 0 && co->output) {
            int d = co->export_to - 1;
            CivCountry *o = &c->countries[d];
            if (n->relation[d] != CIV_REL_WAR && !(o->sanctions & (1u << co->country))) {
                uint32_t qty = OG_MIN((uint32_t)co->output / 3, n->stock[out]);
                n->stock[out] -= qty;
                o->stock[out] = OG_MIN(STOCK_MAX, o->stock[out] + qty);
                uint32_t value = og_civ_convert(c, d, co->country, (uint32_t)OG_MIN((uint64_t)qty * o->price[out], (uint64_t)MONEY_MAX));
                co->cash = addm(co->cash, value / 4);
            }
        }
    }

    for (int g = 0; g < CIV_GUILDS; g++) {
        CivGuild *gd = &c->guilds[g];
        if (!gd->active) continue;
        CivCountry *n = &c->countries[gd->country];
        gd->funds = addm(gd->funds, local(c, gd->country, 20u * gd->level));
        if (c->day % 4 == 0) {
            switch (gd->kind) {
            case 0: n->gdp = addm(n->gdp, 100); break;
            case 1: n->approval = adj(n->approval, -1); break;
            case 2: n->health = adj(n->health, 1); break;
            case 3: c->teams[gd->country].rating = adj(c->teams[gd->country].rating, rnd(c, 3) == 0); break;
            case 4: n->army = OG_MIN(n->army + 10u * gd->level, 200000u); break;
            default: n->culture_level = adj(n->culture_level, 1); break;
            }
        }
    }

    /* World games every 120 days. */
    if (c->day % 120 == 0) {
        c->olympics = 5;
        memset(c->medals, 0, sizeof(c->medals));
        news(c, "The World Games have begun.");
    }
    if (c->olympics) {
        for (int e = 0; e < 4; e++) {
            int best = 0, score = -1;
            for (int i = 0; i < OG_COUNTRIES; i++) {
                int s = c->teams[i].rating + c->countries[i].health / 3 + (int)rnd(c, 80);
                if (s > score) { score = s; best = i; }
            }
            c->medals[best]++;
        }
        if (--c->olympics == 0) {
            int best = 0;
            for (int i = 1; i < OG_COUNTRIES; i++) if (c->medals[i] > c->medals[best]) best = i;
            news(c, "%s topped the World Games with %u medals.", c->countries[best].name, c->medals[best]);
            c->countries[best].happiness = adj(c->countries[best].happiness, 10);
        }
    }

    for (int i = 0; i < CIV_BUILDS; i++) {
        CivBuild *b = &c->builds[i];
        if (!b->active) continue;
        const BuildKind *k = &build_kinds[b->kind];
        CivPlayer *o = &c->players[b->owner];
        int bc = og_country_at(b->x, b->z);
        if (k->good >= 0) {
            uint32_t made = (uint32_t)k->yield * b->level;
            o->goods[k->good] = (uint16_t)OG_MIN(5000u, (uint32_t)o->goods[k->good] + made);
        } else if (b->kind == 7) {
            c->countries[bc].army = OG_MIN(c->countries[bc].army + 5u * b->level, 200000u);
        }
    }

    for (int i = 0; i < w->member_count; i++) {
        CivPlayer *p = &c->players[i];
        int here = og_civ_player_country(w, i);
        p->visited |= (uint16_t)(1u << here);
        if (c->day % 20 == 0 && p->age < 100) p->age++;
        if (p->job >= CIV_JOB_POLICE && p->job < CIV_JOB_COUNT) {
            CivCountry *home = &c->countries[p->citizenship];
            uint32_t pay = local(c, p->citizenship, 50 + p->rank * 12u + p->education / 2u);
            uint32_t tax = pay * home->tax / 100;
            home->treasury = addm(home->treasury, tax);
            p->wallet[p->citizenship] = addm(p->wallet[p->citizenship], pay - tax);
        }
        for (int k = 0; k < CIV_PROPERTIES; k++) {
            if (!p->property_country[k]) continue;
            int pc = p->property_country[k] - 1;
            CivCountry *n = &c->countries[pc];
            uint32_t rent = og_civ_property_cost(p->property_kind[k]) / 80;
            if (p->property_kind[k] == 5) rent = rent * (50 + n->tourism) / 100;
            else rent = rent * (60 + n->stability / 2 + c->cycle / 4) / 100;
            p->wallet[pc] = addm(p->wallet[pc], local(c, pc, rent));
        }
        for (int k = 0; k < CIV_BONDS; k++) {
            if (!p->bond_country[k]) continue;
            if (p->bond_days[k]) { p->bond_days[k]--; continue; }
            int bc = p->bond_country[k] - 1;
            CivCountry *n = &c->countries[bc];
            uint32_t back = addm(p->bond_value[k], (uint64_t)p->bond_value[k] * (n->interest + 5u) / 100);
            if (n->treasury >= back) {
                n->treasury -= back;
                p->wallet[bc] = addm(p->wallet[bc], back);
            } else {
                p->wallet[bc] = addm(p->wallet[bc], p->bond_value[k] / 2);
                news(c, "%s defaulted on its bonds.", n->name);
            }
            p->bond_country[k] = 0;
            p->bond_value[k] = 0;
        }
        uint32_t living = (uint32_t)p->children * 8 + (p->pet ? 3 : 0) + (p->insurance ? 10 : 0);
        if (living) p->wallet[p->citizenship] = subm(p->wallet[p->citizenship], local(c, p->citizenship, living));
        if (p->insurance && p->health < 50) p->health = adj(p->health, 15);
        if (c->countries[here].epidemic && rnd(c, 4) == 0) p->health = adj(p->health, -8);
        int mood = 40 + (p->married ? 10 : 0) + p->children * 3 + (p->pet ? 5 : 0) + p->home_level * 3 +
                   (p->job ? 5 : -5) - (p->jail ? 30 : 0) + c->countries[here].happiness / 5;
        p->happiness = adj(p->happiness, mood > p->happiness ? 1 : mood < p->happiness ? -1 : 0);
        if (c->day % 5 == 0) p->fitness = adj(p->fitness, -1);
        if (p->fame && c->day % 10 == 0) p->fame--;
        if (p->fame > 30) p->wallet[p->citizenship] = addm(p->wallet[p->citizenship], local(c, p->citizenship, p->fame));
        if (p->fitness > 70 && c->day % 3 == 0) p->health = adj(p->health, 2);
        if (p->guild < CIV_GUILDS) {
            CivGuild *gd = &c->guilds[p->guild];
            if (!gd->active) p->guild = CIV_NONE;
            else if (gd->kind == 0) p->wallet[gd->country] = addm(p->wallet[gd->country], local(c, gd->country, 10u * gd->level));
            else if (gd->kind == 1 && rnd(c, 3) == 0) p->skills[CIV_SKILL_POLITICS] = adj(p->skills[CIV_SKILL_POLITICS], 1);
        }

        int owned_n = 0, held = 0, langs = 0, props = 0;
        for (int k = 0; k < CIV_COMPANIES; k++) owned_n += c->companies[k].active && c->companies[k].owner == i;
        for (int h = 0; h < CIV_HOLDINGS; h++) held += p->holding_company[h] < CIV_COMPANIES;
        for (int l = 0; l < OG_COUNTRIES; l++) langs += p->languages[l] >= 60;
        for (int k = 0; k < CIV_PROPERTIES; k++) props += p->property_country[k] != 0;
        if (p->job != CIV_JOB_NONE) milestone(w, i, 0);
        if (owned_n) milestone(w, i, 1);
        if (p->home < OG_COUNTRIES) milestone(w, i, 2);
        if (held) milestone(w, i, 3);
        if (bits(p->visited) >= OG_COUNTRIES) milestone(w, i, 4);
        if (langs >= 3) milestone(w, i, 5);
        if (p->kills >= 10) milestone(w, i, 6);
        if (c->champion < CIV_TEAMS && p->team == c->champion) milestone(w, i, 7);
        if (p->job == CIV_JOB_OFFICIAL) milestone(w, i, 8);
        if (og_civ_net_worth(w, i) >= 1000000) milestone(w, i, 9);
        if (p->married && p->children) milestone(w, i, 10);
        if (props >= 3) milestone(w, i, 11);
        if (p->education >= 80) milestone(w, i, 12);
        if (p->fame >= 50) milestone(w, i, 13);
        if (p->achievements >= 10) milestone(w, i, 14);
        if (p->guild < CIV_GUILDS && c->guilds[p->guild].leader == i) milestone(w, i, 15);
    }
}

static bool more_apply(OgWorld *w, int actor, const CivAction *a, const char **reason) {
    OgCiv *c = w->civ;
    OgMember *m = &w->members[actor];
    CivPlayer *p = &c->players[actor];
    int here = og_civ_player_country(w, actor);
    CivCountry *n = &c->countries[here];
    CivCountry *home = &c->countries[p->citizenship];
    uint32_t amt = a->amount;
#define SHIFT(e) do { \
        if (p->cooldown >= 5) NO("You have done enough today"); \
        if (m->life.energy < (e)) NO("You are too tired"); \
        m->life.energy = (uint8_t)(m->life.energy - (e)); p->cooldown++; } while (0)
#define PAY(country, base) do { if (!spend(p, (country), local(c, (country), (base)))) NO("Not enough currency"); } while (0)
#define RULER() do { if (home->ruler != actor) NO("Only the head of state can do that"); } while (0)
#define TREASURY(base) do { uint32_t t_ = local(c, p->citizenship, (base)); \
        if (home->treasury < t_) NO("The treasury cannot afford this"); \
        home->treasury -= t_; } while (0)

    switch (a->op) {
    case CIV_OP_CAREER: {
        if (a->x < CIV_JOB_POLICE || a->x >= CIV_JOB_COUNT) NO("Unknown career");
        if (p->job == CIV_JOB_OFFICIAL) NO("Resign from office first");
        static const uint8_t need[] = {10, 50, 30, 50, 0, 20, 40};
        if (p->education < need[a->x - CIV_JOB_POLICE]) NO("You need more education for this career");
        if (a->x == CIV_JOB_POLICE && p->wanted) NO("The police will not hire a wanted person");
        p->job = (uint8_t)a->x;
        p->employer = CIV_NONE;
        p->rank = 0;
        return true;
    }
    case CIV_OP_DUTY: {
        if (p->job < CIV_JOB_POLICE || p->job >= CIV_JOB_COUNT) NO("Choose a career first");
        SHIFT(10);
        switch (p->job) {
        case CIV_JOB_POLICE: n->crime = adj(n->crime, -2); skill(p, CIV_SKILL_COMBAT, 1); break;
        case CIV_JOB_DOCTOR: n->health = adj(n->health, 1); if (n->epidemic) { n->epidemic--; } break;
        case CIV_JOB_TEACHER: n->education = adj(n->education, 1); break;
        case CIV_JOB_SCIENTIST: n->tech = adj(n->tech, 1); break;
        case CIV_JOB_ARTIST: n->culture_level = adj(n->culture_level, 1); p->fame = adj(p->fame, 1); break;
        case CIV_JOB_JOURNALIST: n->corruption = adj(n->corruption, -2); skill(p, CIV_SKILL_POLITICS, 1); break;
        default: n->infrastructure = adj(n->infrastructure, 1); skill(p, CIV_SKILL_INDUSTRY, 1); break;
        }
        earn(p, here, local(c, here, 40 + p->rank * 10u));
        p->reputation = adj(p->reputation, 1);
        if (p->rank < 10 && rnd(c, 8) == 0) p->rank++;
        if (p->quest == 5 && p->quest_amount) p->quest_amount--;
        return true;
    }
    case CIV_OP_GUILD_CREATE: {
        if (p->guild < CIV_GUILDS) NO("Leave your current organization first");
        if (a->x < 0 || a->x >= 6) NO("Unknown organization type");
        int slot = -1;
        for (int i = 0; i < CIV_GUILDS; i++) if (!c->guilds[i].active) { slot = i; break; }
        if (slot < 0) NO("There are too many organizations");
        PAY(here, 1000);
        CivGuild *g = &c->guilds[slot];
        memset(g, 0, sizeof(*g));
        g->active = 1; g->leader = (uint8_t)actor; g->country = (uint8_t)here; g->kind = (uint8_t)a->x; g->level = 1;
        g->funds = local(c, here, 500);
        if (a->text && a->text[0]) snprintf(g->name, sizeof(g->name), "%.23s", a->text);
        else snprintf(g->name, sizeof(g->name), "%.10s %s", m->name, og_civ_guild_kind(a->x));
        clean(g->name, sizeof(g->name), "Organization");
        p->guild = (uint8_t)slot;
        news(c, "%.20s founded %s.", m->name, g->name);
        return true;
    }
    case CIV_OP_GUILD_JOIN:
        if (a->x < 0 || a->x >= CIV_GUILDS || !c->guilds[a->x].active) NO("Unknown organization");
        if (p->guild < CIV_GUILDS) NO("Leave your current organization first");
        p->guild = (uint8_t)a->x;
        return true;
    case CIV_OP_GUILD_LEAVE: {
        if (p->guild >= CIV_GUILDS) NO("You are not in an organization");
        CivGuild *g = &c->guilds[p->guild];
        int idx = p->guild;
        p->guild = CIV_NONE;
        if (g->leader == actor) {
            g->leader = CIV_NONE;
            for (int i = 0; i < w->member_count; i++) if (c->players[i].guild == idx) { g->leader = (uint8_t)i; break; }
            if (g->leader == CIV_NONE) { earn(p, g->country, g->funds); memset(g, 0, sizeof(*g)); }
        }
        return true;
    }
    case CIV_OP_GUILD_FUND: {
        if (p->guild >= CIV_GUILDS) NO("You are not in an organization");
        CivGuild *g = &c->guilds[p->guild];
        if (!amt || !spend(p, g->country, amt)) NO("Not enough currency");
        g->funds = addm(g->funds, amt);
        return true;
    }
    case CIV_OP_GUILD_UPGRADE: {
        if (p->guild >= CIV_GUILDS || c->guilds[p->guild].leader != actor) NO("Only the leader can do that");
        CivGuild *g = &c->guilds[p->guild];
        uint32_t cost = local(c, g->country, 2000u * g->level);
        if (g->level >= 5) NO("The organization is fully upgraded");
        if (g->funds < cost) NO("The organization needs more funds");
        g->funds -= cost;
        g->level++;
        g->prestige = (uint16_t)OG_MIN(60000, g->prestige + 10);
        return true;
    }
    case CIV_OP_MARRY:
        if (p->married) NO("You are already married");
        if (p->partner >= OG_COUNTRIES) NO("Find a partner by meeting people first");
        PAY(here, 800);
        p->married = 1;
        p->happiness = adj(p->happiness, 20);
        news(c, "%.20s got married in %s.", m->name, n->capital);
        return true;
    case CIV_OP_DIVORCE:
        if (!p->married) NO("You are not married");
        if (p->spouse_player && p->spouse_player <= w->member_count) {
            CivPlayer *q = &c->players[p->spouse_player - 1];
            q->married = 0; q->spouse_player = 0; q->partner = CIV_NONE;
        }
        p->spouse_player = 0;
        p->married = 0;
        p->partner = CIV_NONE;
        p->happiness = adj(p->happiness, -20);
        return true;
    case CIV_OP_CHILD:
        if (!p->married) NO("Get married first");
        if (p->home >= OG_COUNTRIES) NO("Buy a home first");
        if (p->children >= 5) NO("Your family is already large");
        PAY(here, 500);
        p->children++;
        p->happiness = adj(p->happiness, 10);
        return true;
    case CIV_OP_FAMILY_TIME:
        if (!p->married && !p->children) NO("You have no family yet");
        SHIFT(5);
        p->happiness = adj(p->happiness, 8);
        return true;
    case CIV_OP_EXERCISE:
        SHIFT(8);
        p->fitness = adj(p->fitness, 4);
        p->health = adj(p->health, 3);
        skill(p, CIV_SKILL_SPORT, 1);
        return true;
    case CIV_OP_RELAX:
        if (p->cooldown >= 5) NO("You have done enough today");
        PAY(here, 30);
        p->cooldown++;
        p->happiness = adj(p->happiness, 10);
        m->life.energy = adj(m->life.energy, 20);
        return true;
    case CIV_OP_PET:
        if (a->x < 1 || a->x > 3) NO("Unknown pet");
        if (p->pet) NO("You already have a pet");
        PAY(here, a->x == 3 ? 1500 : 150);
        p->pet = (uint8_t)a->x;
        return true;
    case CIV_OP_OUTFIT:
        if (a->x < 0 || a->x > 4) NO("Unknown outfit");
        PAY(here, 100u * (uint32_t)(a->x + 1));
        p->outfit = (uint8_t)a->x;
        p->reputation = adj(p->reputation, 1);
        return true;
    case CIV_OP_INSURE:
        p->insurance = !p->insurance;
        return true;
    case CIV_OP_LICENSE:
        if (p->license) NO("You already have a license");
        PAY(here, 100);
        p->license = 1;
        return true;
    case CIV_OP_PROPERTY_BUY: {
        if (a->x < 0 || a->x >= 6) NO("Unknown property");
        int slot = -1;
        for (int i = 0; i < CIV_PROPERTIES; i++) if (!p->property_country[i]) { slot = i; break; }
        if (slot < 0) NO("You own the maximum number of properties");
        PAY(here, og_civ_property_cost(a->x));
        p->property_country[slot] = (uint8_t)(here + 1);
        p->property_kind[slot] = (uint8_t)a->x;
        return true;
    }
    case CIV_OP_PROPERTY_SELL: {
        if (a->x < 0 || a->x >= CIV_PROPERTIES || !p->property_country[a->x]) NO("You do not own that property");
        int pc = p->property_country[a->x] - 1;
        uint32_t value = og_civ_property_cost(p->property_kind[a->x]) * (70u + c->cycle / 2u) / 100;
        earn(p, pc, local(c, pc, value));
        p->property_country[a->x] = 0;
        p->property_kind[a->x] = 0;
        return true;
    }
    case CIV_OP_BOND: {
        if (a->x < 0 || a->x >= OG_COUNTRIES || !amt) NO("Invalid bond");
        int slot = -1;
        for (int i = 0; i < CIV_BONDS; i++) if (!p->bond_country[i]) { slot = i; break; }
        if (slot < 0) NO("You hold the maximum number of bonds");
        if (!spend(p, a->x, amt)) NO("Not enough currency");
        c->countries[a->x].treasury = addm(c->countries[a->x].treasury, amt);
        p->bond_country[slot] = (uint8_t)(a->x + 1);
        p->bond_days[slot] = 20;
        p->bond_value[slot] = amt;
        return true;
    }
    case CIV_OP_RESEARCH: case CIV_OP_ADVERTISE: {
        CivCompany *k = owned(c, actor, a->x);
        if (!k) NO("You do not own that company");
        uint32_t cost = local(c, k->country, 500);
        if (k->cash <= cost) NO("The company needs more cash");
        k->cash -= cost;
        if (a->op == CIV_OP_RESEARCH) k->research = adj(k->research, 5);
        else k->brand = adj(k->brand, 10);
        return true;
    }
    case CIV_OP_EXPORT: {
        CivCompany *k = owned(c, actor, a->x);
        if (!k) NO("You do not own that company");
        if (a->y < 0 || a->y > OG_COUNTRIES || a->y == k->country + 1) NO("Choose another country");
        k->export_to = (uint8_t)a->y;
        return true;
    }
    case CIV_OP_ACQUIRE: {
        if (a->x < 0 || a->x >= CIV_COMPANIES || !c->companies[a->x].active) NO("Unknown company");
        CivCompany *k = &c->companies[a->x];
        if (k->owner != CIV_NONE) NO("That company already has an owner");
        int mine = 0;
        for (int i = 0; i < CIV_COMPANIES; i++) mine += c->companies[i].active && c->companies[i].owner == actor;
        if (mine >= 5) NO("You can own at most five companies");
        uint64_t price = (uint64_t)k->cash + (uint64_t)k->share_price * k->shares / 2;
        if (!spend(p, k->country, price)) NO("Not enough currency to acquire this company");
        k->owner = (uint8_t)actor;
        news(c, "%.20s acquired %s.", m->name, k->name);
        return true;
    }
    case CIV_OP_RELOCATE: {
        CivCompany *k = owned(c, actor, a->x);
        if (!k) NO("You do not own that company");
        if (k->country == here) NO("The company is already here");
        if (!spend(p, k->country, local(c, k->country, 1000))) NO("Relocation costs 1000");
        k->cash = og_civ_convert(c, k->country, here, k->cash);
        k->share_price = (uint16_t)OG_CLAMP(og_civ_convert(c, k->country, here, k->share_price), (uint32_t)1, (uint32_t)60000);
        k->country = (uint8_t)here;
        k->export_to = 0;
        return true;
    }
    case CIV_OP_SANCTION:
        RULER();
        if (a->x < 0 || a->x >= OG_COUNTRIES || a->x == p->citizenship) NO("Choose another country");
        home->sanctions ^= (uint16_t)(1u << a->x);
        if (home->sanctions & (1u << a->x)) {
            home->opinion[a->x] = c->countries[a->x].opinion[p->citizenship] = adjo(home->opinion[a->x], -15);
            news(c, "%s imposed sanctions on %s.", home->name, c->countries[a->x].name);
        }
        return true;
    case CIV_OP_WONDER:
        RULER();
        if (a->x < 0 || a->x >= CIV_WONDERS) NO("Unknown project");
        if (home->wonder) NO("A national project is already under construction");
        if (home->wonders & (1u << a->x)) NO("That project is already built");
        TREASURY(20000);
        home->wonder = (uint8_t)(a->x + 1);
        home->wonder_progress = 0;
        news(c, "%s began building the %s.", home->name, og_civ_wonder(a->x));
        return true;
    case CIV_OP_REFORM:
        RULER();
        if (a->x < 0 || a->x >= CIV_GOV_COUNT || a->x == home->government) NO("Choose a different form of government");
        home->government = (uint8_t)a->x;
        home->stability = adj(home->stability, -15);
        news(c, "%s reformed into a %s.", home->name, og_civ_government(a->x));
        return true;
    case CIV_OP_PARDON:
        RULER();
        if (a->target < 0 || a->target >= w->member_count) NO("Choose a player");
        c->players[a->target].jail = 0;
        c->players[a->target].wanted = 0;
        return true;
    case CIV_OP_SUBSIDY: {
        RULER();
        if (a->x < 0 || a->x >= CIV_COMPANIES || !c->companies[a->x].active || c->companies[a->x].country != p->citizenship)
            NO("Choose a company in your country");
        TREASURY(5000);
        c->companies[a->x].cash = addm(c->companies[a->x].cash, local(c, p->citizenship, 5000));
        return true;
    }
    case CIV_OP_CLEANUP:
        RULER();
        TREASURY(6000);
        home->pollution = adj(home->pollution, -10);
        home->corruption = adj(home->corruption, -5);
        return true;
    case CIV_OP_CREATE_ART:
        SHIFT(10);
        if (p->art < 60000) p->art++;
        p->fame = adj(p->fame, 1);
        n->culture_level = adj(n->culture_level, rnd(c, 3) == 0);
        earn(p, here, local(c, here, 10 + p->fame * 2u + rnd(c, 30)));
        return true;
    case CIV_OP_INVENT:
        if (p->education < 40) NO("You need 40 education to invent");
        SHIFT(15);
        if (rnd(c, 100) < 20u + p->education / 2u) {
            if (p->inventions < 60000) p->inventions++;
            n->tech = adj(n->tech, 2);
            p->fame = adj(p->fame, 3);
            earn(p, here, local(c, here, 300));
            news(c, "%.20s patented a new invention in %s.", m->name, n->name);
        }
        return true;
    case CIV_OP_TOUR:
        PAY(here, 60);
        SHIFT(5);
        p->visited |= (uint16_t)(1u << here);
        p->happiness = adj(p->happiness, 8);
        p->languages[here] = adj(p->languages[here], 5);
        n->tourism = adj(n->tourism, 1);
        return true;
    case CIV_OP_VOLUNTEER:
        SHIFT(10);
        p->reputation = adj(p->reputation, 2);
        n->happiness = adj(n->happiness, 1);
        return true;
    case CIV_OP_WORSHIP:
        SHIFT(3);
        p->happiness = adj(p->happiness, 5);
        return true;
    case CIV_OP_BOUNTY:
        if (a->target < 0 || a->target >= w->member_count || a->target == actor) NO("Choose another player");
        if (amt < 100 || !spend(p, 0, amt)) NO("Bounties need at least 100 of the base currency");
        c->players[a->target].bounty = addm(c->players[a->target].bounty, amt);
        news(c, "A bounty was placed on %.20s.", w->members[a->target].name);
        return true;
    case CIV_OP_HUNT: {
        if (a->target < 0 || a->target >= w->member_count || a->target == actor) NO("Choose another player");
        CivPlayer *t = &c->players[a->target];
        OgMember *tm = &w->members[a->target];
        if (!t->bounty && !t->wanted) NO("That player has no bounty");
        if (hypot(tm->x - m->x, tm->z - m->z) > 30) NO("Get closer to your target");
        SHIFT(10);
        if (p->skills[CIV_SKILL_COMBAT] + (int)rnd(c, 50) > t->skills[CIV_SKILL_COMBAT] + (int)rnd(c, 50)) {
            earn(p, 0, t->bounty + t->wanted * 50u);
            t->bounty = 0;
            t->wanted = 0;
            t->jail = 2;
            news(c, "%.20s captured %.20s.", m->name, tm->name);
        } else p->health = adj(p->health, -20);
        return true;
    }
    case CIV_OP_BRIBE:
        if (!p->wanted) NO("You are not wanted");
        PAY(here, 150);
        if (rnd(c, 100) < 30u + n->corruption) p->wanted = 0;
        else { p->jail = 3; p->wanted = 0; }
        return true;
    case CIV_OP_SMUGGLE: {
        if (a->x < 0 || a->x >= CIV_GOODS || !amt || amt > p->goods[a->x]) NO("You do not have those goods");
        SHIFT(5);
        p->goods[a->x] = (uint16_t)(p->goods[a->x] - amt);
        if (rnd(c, 100) < 20u + p->wanted * 10u) { p->jail = 2; return true; }
        earn(p, here, (uint64_t)og_civ_price(c, here, a->x) * amt * 13 / 10);
        if (p->wanted < 5) p->wanted++;
        return true;
    }
    case CIV_OP_OLYMPICS:
        if (!c->olympics) NO("The World Games are not taking place");
        SHIFT(15);
        if (p->skills[CIV_SKILL_SPORT] + p->fitness / 2 + (int)rnd(c, 60) > 80) {
            c->medals[p->citizenship]++;
            if (p->medals < 255) p->medals++;
            p->fame = adj(p->fame, 5);
            news(c, "%.20s won a medal at the World Games.", m->name);
        }
        return true;
    case CIV_OP_RACE:
        if (!p->car_model) NO("Buy a car before racing");
        if (!p->license) NO("Get a driving license first");
        PAY(here, 100);
        SHIFT(10);
        if ((int)rnd(c, 100) < 20 + p->car_model * 15) {
            earn(p, here, local(c, here, 300));
            p->fame = adj(p->fame, 1);
        }
        return true;
    case CIV_OP_CASINO:
        if (!amt || amt > 5000 || !spend(p, here, amt)) NO("Invalid wager");
        if (rnd(c, 100) < 47) earn(p, here, (uint64_t)amt * 2);
        return true;
    case CIV_OP_GO_HOME:
        if (p->home >= OG_COUNTRIES) NO("You do not own a home");
        if (m->life.driving) NO("Exit the car first");
        teleport(w, m, p->home);
        m->life.energy = 100;
        return true;
    case CIV_OP_SPY:
        RULER();
        if (a->x < 0 || a->x >= OG_COUNTRIES || a->x == p->citizenship) NO("Choose another country");
        TREASURY(4000);
        if (rnd(c, 2)) {
            home->tech = adj(home->tech, 3);
            c->countries[a->x].stability = adj(c->countries[a->x].stability, -5);
        } else {
            home->opinion[a->x] = c->countries[a->x].opinion[p->citizenship] = adjo(home->opinion[a->x], -20);
            news(c, "Spies from %s were caught in %s.", home->name, c->countries[a->x].name);
        }
        return true;
    case CIV_OP_ARREST:
        if (p->wanted < 2) NO("You are not wanted");
        p->jail = (uint8_t)(1 + p->wanted / 2);
        p->wanted = 0;
        news(c, "%.20s was caught by the police in %s.", m->name, n->capital);
        return true;
    case CIV_OP_ESCAPE:
        if (p->wanted < 2) NO("You are not wanted");
        p->wanted = 1;
        return true;
    case CIV_OP_CHOP: {
        if (og_city_contains(m->x, m->z)) NO("Go to the countryside to gather timber");
        if (m->life.energy < 5) NO("You are too tired");
        if (p->goods[CIV_TIMBER] > 4990) NO("You cannot carry more");
        m->life.energy -= 5;
        p->goods[CIV_TIMBER] = (uint16_t)(p->goods[CIV_TIMBER] + 4 + p->skills[CIV_SKILL_INDUSTRY] / 20);
        skill(p, CIV_SKILL_INDUSTRY, 1);
        return true;
    }
    case CIV_OP_BUILD: {
        if (a->x < 0 || a->x >= CIV_BUILD_KINDS) NO("Unknown building");
        if (m->life.driving) NO("Exit the car first");
        const BuildKind *k = &build_kinds[a->x];
        double dist = k->half + 3;
        int32_t bx = (int32_t)floor(m->x + sin(m->yaw) * dist), bz = (int32_t)floor(m->z + cos(m->yaw) * dist);
        double cx, cz;
        og_country_center(og_country_at(bx, bz), &cx, &cz);
        if (fabs(bx - cx) < OG_CITY_EDGE + 30 && fabs(bz - cz) < OG_CITY_EDGE + 30) NO("Build in the countryside");
        if (fabs(bx - cx) < k->half + 8 || fabs(bz - cz) < k->half + 8) NO("Build away from the road");
        OgSite s;
        if (og_site_near(bx, bz, k->half + 5, &s)) NO("Build away from landmarks");
        if (og_world_height(w, bx, bz) < 1) NO("Build on dry land");
        int slot = -1, mine = 0;
        for (int i = 0; i < CIV_BUILDS; i++) {
            CivBuild *b = &c->builds[i];
            if (!b->active) { if (slot < 0) slot = i; continue; }
            mine += b->owner == actor;
            double gap = build_kinds[b->kind].half + k->half + 2;
            if (fabs((double)b->x - bx) < gap && fabs((double)b->z - bz) < gap) NO("Too close to another building");
        }
        if (slot < 0 || mine >= 12) NO("You cannot build any more");
        for (int i = 0; i < w->member_count; i++)
            if (fabs(w->members[i].x - bx) < k->half + 1 && fabs(w->members[i].z - bz) < k->half + 1) NO("Someone is standing there");
        if (p->goods[CIV_TIMBER] < k->timber || p->goods[CIV_STEEL] < k->steel) NO("You need more timber and steel");
        p->goods[CIV_TIMBER] = (uint16_t)(p->goods[CIV_TIMBER] - k->timber);
        p->goods[CIV_STEEL] = (uint16_t)(p->goods[CIV_STEEL] - k->steel);
        c->builds[slot] = (CivBuild){1, (uint8_t)actor, (uint8_t)a->x, 1, bx, bz, (uint8_t)(a->y & 3)};
        skill(p, CIV_SKILL_INDUSTRY, 2);
        if (p->quest == 7) p->quest_amount = 0;
        return true;
    }
    case CIV_OP_DEMOLISH: case CIV_OP_BUILD_UPGRADE: {
        if (a->x < 0 || a->x >= CIV_BUILDS || !c->builds[a->x].active || c->builds[a->x].owner != actor)
            NO("You do not own that building");
        CivBuild *b = &c->builds[a->x];
        const BuildKind *k = &build_kinds[b->kind];
        if (a->op == CIV_OP_DEMOLISH) {
            p->goods[CIV_TIMBER] = (uint16_t)OG_MIN(5000, p->goods[CIV_TIMBER] + k->timber / 2);
            p->goods[CIV_STEEL] = (uint16_t)OG_MIN(5000, p->goods[CIV_STEEL] + k->steel / 2);
            memset(b, 0, sizeof(*b));
            return true;
        }
        if (b->level >= 3) NO("This building is fully upgraded");
        if (p->goods[CIV_TIMBER] < k->timber || p->goods[CIV_STEEL] < k->steel) NO("You need more timber and steel");
        p->goods[CIV_TIMBER] = (uint16_t)(p->goods[CIV_TIMBER] - k->timber);
        p->goods[CIV_STEEL] = (uint16_t)(p->goods[CIV_STEEL] - k->steel);
        b->level++;
        return true;
    }
    case CIV_OP_ACTIVITY: {
        /* Rewards for street activities: 0 taxi fare, 1 race, 2 soccer goal, 3 patrol, 4 courier rush. */
        static const uint32_t reward[] = {40, 150, 20, 60, 80, 400};
        if (a->x < 0 || a->x > 5) NO("Unknown activity");
        if (p->cooldown >= 8) NO("You have done enough activities today");
        p->cooldown++;
        earn(p, here, local(c, here, reward[a->x]));
        if (a->x == 2) {
            skill(p, CIV_SKILL_SPORT, 2);
            p->goals = (uint16_t)OG_MIN(60000, p->goals + 1);
            if (p->quest == 4 && p->quest_amount) p->quest_amount--;
        } else if (a->x == 3) {
            n->crime = adj(n->crime, -1);
            skill(p, CIV_SKILL_COMBAT, 1);
        } else if (a->x == 1) p->fame = adj(p->fame, 1);
        else skill(p, CIV_SKILL_TRADE, 1);
        return true;
    }
    case CIV_OP_FORTIFY:
        RULER();
        TREASURY(8000);
        home->stock[CIV_ARMS] = OG_MIN(STOCK_MAX, home->stock[CIV_ARMS] + 1000);
        home->stability = adj(home->stability, 3);
        return true;
    default:
        return extra_apply(w, actor, a, reason);
    }
#undef SHIFT
#undef PAY
#undef RULER
#undef TREASURY
}

static bool more_validate(const OgCiv *c, int members) {
    if (c->cycle > 100) return false;
    for (int i = 0; i < OG_COUNTRIES; i++) {
        const CivCountry *n = &c->countries[i];
        if (n->pollution > 100 || n->tourism > 100 || n->corruption > 100 || n->happiness > 100 ||
            n->religion >= 6 || n->wonder > CIV_WONDERS || n->wonders >= (1 << CIV_WONDERS) ||
            n->sanctions >= (1 << OG_COUNTRIES)) return false;
    }
    for (int i = 0; i < CIV_COMPANIES; i++) {
        const CivCompany *k = &c->companies[i];
        if (k->active && (k->research > 100 || k->brand > 100 || k->export_to > OG_COUNTRIES)) return false;
    }
    for (int i = 0; i < CIV_GUILDS; i++) {
        const CivGuild *g = &c->guilds[i];
        if (g->active > 1) return false;
        if (g->active && (g->leader >= members || g->country >= OG_COUNTRIES || g->kind >= 6 ||
                          g->level < 1 || g->level > 5 || g->funds > MONEY_MAX || !name_ok(g->name))) return false;
    }
    for (int i = 0; i < members; i++) {
        const CivPlayer *p = &c->players[i];
        if (!p->active) continue;
        if ((p->guild != CIV_NONE && p->guild >= CIV_GUILDS) || p->children > 5 || p->married > 1 ||
            p->happiness > 100 || p->fitness > 100 || p->fame > 100 || p->insurance > 1 || p->license > 1 ||
            p->pet > 3 || p->outfit > 4 || p->bounty > MONEY_MAX) return false;
        for (int k = 0; k < CIV_PROPERTIES; k++)
            if (p->property_country[k] > OG_COUNTRIES || p->property_kind[k] >= 6) return false;
        for (int k = 0; k < CIV_BONDS; k++)
            if (p->bond_country[k] > OG_COUNTRIES || p->bond_value[k] > MONEY_MAX) return false;
    }
    for (int i = 0; i < CIV_BUILDS; i++) {
        const CivBuild *b = &c->builds[i];
        if (b->active > 1) return false;
        if (b->active && (b->owner >= members || b->kind >= CIV_BUILD_KINDS || b->level < 1 || b->level > 3 ||
                          b->turn > 3 || b->x <= -OG_WORLD_LIMIT || b->x >= OG_WORLD_LIMIT ||
                          b->z <= -OG_WORLD_LIMIT || b->z >= OG_WORLD_LIMIT)) return false;
    }
    return true;
}

static void more_serialize(Ser *s, OgCiv *c) {
    s8(s, &c->cycle); s8(s, &c->olympics);
    for (int i = 0; i < OG_COUNTRIES; i++) {
        CivCountry *n = &c->countries[i];
        s16(s, &c->medals[i]);
        uint8_t *b[] = {&n->pollution, &n->tourism, &n->corruption, &n->happiness, &n->religion,
                        &n->epidemic, &n->wonders, &n->wonder};
        for (size_t k = 0; k < OG_ARRAY_LEN(b); k++) s8(s, b[k]);
        s16(s, &n->wonder_progress); s16(s, &n->sanctions);
        for (int h = 0; h < CIV_HISTORY; h++) s16(s, &n->price_history[h]);
    }
    for (int i = 0; i < CIV_COMPANIES; i++) {
        CivCompany *k = &c->companies[i];
        if (!k->active) continue;
        s8(s, &k->research); s8(s, &k->brand); s8(s, &k->export_to); s8(s, &k->strike);
    }
    for (int i = 0; i < OG_MAX_MEMBERS; i++) {
        CivPlayer *p = &c->players[i];
        if (!p->active) continue;
        uint8_t *b[] = {&p->guild, &p->children, &p->married, &p->happiness, &p->fitness, &p->fame, &p->age,
                        &p->insurance, &p->license, &p->pet, &p->outfit};
        for (size_t k = 0; k < OG_ARRAY_LEN(b); k++) s8(s, b[k]);
        sbytes(s, p->property_country, CIV_PROPERTIES);
        sbytes(s, p->property_kind, CIV_PROPERTIES);
        sbytes(s, p->bond_country, CIV_BONDS);
        sbytes(s, p->bond_days, CIV_BONDS);
        for (int k = 0; k < CIV_BONDS; k++) s32(s, &p->bond_value[k]);
        s16(s, &p->milestones); s16(s, &p->visited);
        s16(s, &p->art); s16(s, &p->inventions); s32(s, &p->bounty);
    }
    for (int i = 0; i < CIV_GUILDS; i++) {
        CivGuild *g = &c->guilds[i];
        s8(s, &g->active);
        if (!g->active) continue;
        s8(s, &g->leader); s8(s, &g->country); s8(s, &g->kind); s8(s, &g->level);
        s32(s, &g->funds); s16(s, &g->prestige);
        sstr(s, g->name, CIV_NAME);
    }
    for (int i = 0; i < CIV_BUILDS; i++) {
        CivBuild *b = &c->builds[i];
        s8(s, &b->active);
        if (!b->active) continue;
        s8(s, &b->owner); s8(s, &b->kind); s8(s, &b->level); s8(s, &b->turn);
        uint32_t x = (uint32_t)b->x, z = (uint32_t)b->z;
        s32(s, &x); s32(s, &z);
        b->x = (int32_t)x; b->z = (int32_t)z;
    }
}
