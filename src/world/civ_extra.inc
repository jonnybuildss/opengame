/* Parties, treaties, media, trade routes and personal progression. */

const char *og_civ_party(int k) {
    static const char *const n[] = {"Independent", "Progressive party", "Conservative party", "Centrist party"};
    return k >= 0 && k < 4 ? n[k] : "Independent";
}
const char *og_civ_office(int k) {
    static const char *const n[] = {"None", "Councilor", "Mayor", "Governor", "Minister"};
    return k >= 0 && k < 5 ? n[k] : "None";
}
const char *og_civ_degree(int k) {
    static const char *const n[] = {"None", "Diploma", "Bachelor's degree", "Master's degree", "Doctorate"};
    return k >= 0 && k < 5 ? n[k] : "None";
}
const char *og_civ_treaty(int k) {
    static const char *const n[] = {"Climate accord", "Free trade union", "Defense pact", "Research exchange", "Cultural exchange"};
    return k >= 0 && k < 5 ? n[k] : "Treaty";
}

static void extra_init(OgCiv *c, uint64_t seed) {
    c->climate = 20;
    for (int i = 0; i < OG_COUNTRIES; i++) {
        CivCountry *n = &c->countries[i];
        for (int k = 0; k < 3; k++) n->parties[k] = (uint8_t)(20 + rnd(c, 30));
        n->ruling_party = (uint8_t)(1 + rnd(c, 3));
        n->energy_mix = (uint8_t)(10 + rnd(c, 30));
        n->space = (uint8_t)rnd(c, 10);
        n->navy = (uint8_t)(10 + rnd(c, 30));
        n->airforce = (uint8_t)(10 + rnd(c, 30));
        n->index = 1000;
    }
    for (int i = 0; i < CIV_MEDIA; i++) {
        CivMedia *md = &c->media[i];
        md->owner = CIV_NONE;
        md->country = (uint8_t)(i % OG_COUNTRIES);
        md->audience = (uint8_t)(30 + rnd(c, 40));
        md->stance = 0;
        char word[12];
        proper(seed, md->country, 500 + i, word, sizeof(word));
        snprintf(md->name, sizeof(md->name), "%s Herald", word);
    }
}

static void extra_player_init(CivPlayer *p) {
    p->hunger = 80;
    p->credit = 50;
}

static bool in_treaty(const OgCiv *c, int country, int kind) {
    for (int i = 0; i < CIV_TREATIES; i++)
        if (c->treaties[i].active && c->treaties[i].kind == kind && (c->treaties[i].members & (1u << country))) return true;
    return false;
}

static void extra_day(OgWorld *w) {
    OgCiv *c = w->civ;
    int pollution = 0;
    for (int i = 0; i < OG_COUNTRIES; i++) {
        CivCountry *n = &c->countries[i];
        pollution += n->pollution * (100 - n->energy_mix) / 100;
        if (c->day % 5 == 0) {
            for (int k = 0; k < 3; k++) n->parties[k] = adj(n->parties[k], (int)rnd(c, 5) - 2);
            int r = n->ruling_party - 1;
            if (r >= 0 && r < 3) n->parties[r] = adj(n->parties[r], n->approval > 55 ? 1 : -1);
        }
        if (n->election_in == 60) {
            int best = 0;
            for (int k = 1; k < 3; k++) if (n->parties[k] > n->parties[best]) best = k;
            if (n->ruling_party != best + 1) {
                n->ruling_party = (uint8_t)(best + 1);
                news(c, "The %s took power in %s.", og_civ_party(best + 1), n->name);
                if (n->ruler == CIV_NONE) {
                    if (best == 0) { n->laws |= CIV_LAW_WELFARE | CIV_LAW_PUBLIC_SCHOOLS; n->tax = (uint8_t)OG_MIN(50, n->tax + 3); }
                    if (best == 1) { n->laws = (uint8_t)(n->laws & ~CIV_LAW_WELFARE); n->tax = (uint8_t)OG_MAX(5, n->tax - 3); }
                    if (best == 2) n->laws |= CIV_LAW_FREE_TRADE;
                }
            }
        }
        uint64_t sum = 0; int count = 0;
        for (int k = 0; k < CIV_COMPANIES; k++) {
            CivCompany *co = &c->companies[k];
            if (co->active && co->listed && co->country == i) { sum += (uint64_t)co->share_price * n->rate / 1000; count++; }
        }
        n->index = (uint16_t)OG_CLAMP(count ? sum * 50 / (uint64_t)count : 1000, 1, 65000);
        if (in_treaty(c, i, 0) && c->day % 3 == 0) n->pollution = adj(n->pollution, -1);
        if (in_treaty(c, i, 3) && c->day % 6 == 0) n->tech = adj(n->tech, 1);
        if (in_treaty(c, i, 4) && c->day % 6 == 0) n->culture_level = adj(n->culture_level, 1);
        if (in_treaty(c, i, 1)) n->treasury = addm(n->treasury, local(c, i, 500));
        if (n->space > 50 && c->day % 10 == 0) n->tech = adj(n->tech, 1);
        if (c->climate > 60 && rnd(c, 80) == 0) {
            n->infrastructure = adj(n->infrastructure, -5);
            news(c, "Extreme weather damaged %s.", n->name);
        }
    }
    if (c->day % 4 == 0) c->climate = adj(c->climate, pollution / OG_COUNTRIES > 25 ? 1 : -1);

    for (int i = 0; i < CIV_TREATIES; i++) {
        CivTreaty *t = &c->treaties[i];
        if (!t->active) continue;
        if (t->days) t->days--;
        if (!t->days) { news(c, "The %s expired.", og_civ_treaty(t->kind)); memset(t, 0, sizeof(*t)); continue; }
        int j = (int)rnd(c, OG_COUNTRIES);
        if (!(t->members & (1u << j)) && c->countries[j].ruler == CIV_NONE &&
            c->countries[j].opinion[t->proposer] > 10 && rnd(c, 10) == 0) {
            t->members |= (uint16_t)(1u << j);
            news(c, "%s joined the %s.", c->countries[j].name, og_civ_treaty(t->kind));
        }
        if (t->kind == 2) {
            for (int a = 0; a < OG_COUNTRIES; a++) {
                if (!(t->members & (1u << a))) continue;
                for (int f = 0; f < OG_COUNTRIES; f++) {
                    if (c->countries[a].relation[f] != CIV_REL_WAR || (t->members & (1u << f))) continue;
                    for (int b = 0; b < OG_COUNTRIES; b++)
                        if ((t->members & (1u << b)) && b != a && c->countries[b].ruler == CIV_NONE &&
                            c->countries[b].relation[f] != CIV_REL_WAR && rnd(c, 20) == 0)
                            declare_war(c, b, f);
                }
            }
        }
    }
    if (rnd(c, 50) == 0) {
        for (int i = 0; i < CIV_TREATIES; i++) {
            if (c->treaties[i].active) continue;
            int p = (int)rnd(c, OG_COUNTRIES);
            if (c->countries[p].ruler != CIV_NONE) break;
            int kind = (int)rnd(c, 5);
            c->treaties[i] = (CivTreaty){1, (uint8_t)kind, (uint8_t)p, (uint16_t)(1u << p), 90};
            news(c, "%s proposed a %s.", c->countries[p].name, og_civ_treaty(kind));
            break;
        }
    }

    for (int i = 0; i < CIV_MEDIA; i++) {
        CivMedia *md = &c->media[i];
        CivCountry *n = &c->countries[md->country];
        if (md->stance && c->day % 3 == 0) n->parties[md->stance - 1] = adj(n->parties[md->stance - 1], md->audience / 30 + 1);
        if (md->owner < w->member_count) {
            CivPlayer *o = &c->players[md->owner];
            o->wallet[md->country] = addm(o->wallet[md->country], local(c, md->country, md->audience * 2u));
            if (o->party && c->day % 4 == 0) o->reputation = adj(o->reputation, 1);
        }
        md->audience = adj(md->audience, (int)rnd(c, 3) - 1);
    }

    for (int i = 0; i < CIV_ROUTES; i++) {
        CivRoute *r = &c->routes[i];
        if (!r->active) continue;
        CivCountry *a = &c->countries[r->from], *b = &c->countries[r->to];
        CivPlayer *o = &c->players[r->owner];
        r->profit = 0;
        if (a->relation[r->to] == CIV_REL_WAR || (b->sanctions & (1u << r->from))) continue;
        uint32_t qty = OG_MIN((uint32_t)r->volume, a->stock[r->good]);
        uint64_t cost = (uint64_t)qty * a->price[r->good];
        if (!qty || cost > o->wallet[r->from]) continue;
        uint64_t sale = (uint64_t)qty * b->price[r->good];
        uint32_t tariff = (b->laws & CIV_LAW_FREE_TRADE) || in_treaty(c, r->to, 1) ? 0 : b->tariff;
        sale -= sale * tariff / 100;
        uint32_t back = og_civ_convert(c, r->to, r->from, (uint32_t)OG_MIN(sale, (uint64_t)MONEY_MAX));
        if (back <= cost) continue;
        a->stock[r->good] -= qty;
        b->stock[r->good] = OG_MIN(STOCK_MAX, b->stock[r->good] + qty);
        r->profit = back - (uint32_t)cost;
        o->wallet[r->from] = addm(o->wallet[r->from], r->profit);
    }

    for (int i = 0; i < w->member_count; i++) {
        CivPlayer *p = &c->players[i];
        p->hunger = adj(p->hunger, -8);
        if (p->hunger < 30 && p->goods[CIV_FOOD]) { p->goods[CIV_FOOD]--; p->hunger = adj(p->hunger, 40); }
        if (!p->hunger) p->health = adj(p->health, -5);
        if (p->office) {
            uint32_t pay = local(c, p->citizenship, 30u * p->office);
            c->countries[p->citizenship].treasury = subm(c->countries[p->citizenship].treasury, pay);
            p->wallet[p->citizenship] = addm(p->wallet[p->citizenship], pay);
        }
        if (p->degree && p->job) p->wallet[p->citizenship] = addm(p->wallet[p->citizenship], local(c, p->citizenship, 8u * p->degree));
        if (p->pension) {
            uint32_t put = local(c, p->citizenship, 10);
            if (p->age < 65 && p->wallet[p->citizenship] >= put) {
                p->wallet[p->citizenship] -= put;
                p->pension_fund = addm(p->pension_fund, put);
            }
        }
        p->pension_fund = addm(p->pension_fund, p->pension_fund / 500);
        if (p->age >= 65 && p->pension_fund) {
            uint32_t out = OG_MIN(p->pension_fund, local(c, p->citizenship, 40));
            p->pension_fund -= out;
            p->wallet[p->citizenship] = addm(p->wallet[p->citizenship], out);
        }
        if (c->day % 5 == 0) p->credit = adj(p->credit, p->loan ? -1 : 1);
        if (p->spouse_player && p->spouse_player <= w->member_count) p->happiness = adj(p->happiness, 1);
    }
}

static bool extra_apply(OgWorld *w, int actor, const CivAction *a, const char **reason) {
    OgCiv *c = w->civ;
    OgMember *m = &w->members[actor];
    CivPlayer *p = &c->players[actor];
    int here = og_civ_player_country(w, actor);
    CivCountry *home = &c->countries[p->citizenship];
    int me = p->citizenship;
    uint32_t amt = a->amount;
    bool target_ok = a->target >= 0 && a->target < w->member_count && a->target != actor;
#define PAY(country, base) do { if (!spend(p, (country), local(c, (country), (base)))) NO("Not enough currency"); } while (0)
#define RULER() do { if (home->ruler != actor) NO("Only the head of state can do that"); } while (0)
#define TREASURY(base) do { uint32_t t_ = local(c, me, (base)); \
        if (home->treasury < t_) NO("The treasury cannot afford this"); \
        home->treasury -= t_; } while (0)

    switch (a->op) {
    case CIV_OP_EAT:
        if (p->hunger >= 100) NO("You are not hungry");
        if (p->goods[CIV_FOOD]) p->goods[CIV_FOOD]--;
        else if (!spend(p, here, og_civ_price(c, here, CIV_FOOD) * 2)) NO("Not enough currency for a meal");
        p->hunger = adj(p->hunger, 50);
        m->life.energy = adj(m->life.energy, 15);
        return true;
    case CIV_OP_DEGREE:
        if (p->degree >= 4) NO("You hold the highest degree");
        if (p->education < 25 * (p->degree + 1)) NO("Study more before taking this degree");
        PAY(here, 300u * (p->degree + 1u));
        p->degree++;
        p->reputation = adj(p->reputation, 3);
        return true;
    case CIV_OP_JOIN_PARTY:
        if (a->x < 0 || a->x > 3) NO("Unknown party");
        p->party = (uint8_t)a->x;
        return true;
    case CIV_OP_VOTE:
        if (!p->party) NO("Join a party first");
        if (p->cooldown >= 5) NO("You have done enough today");
        p->cooldown++;
        home->parties[p->party - 1] = adj(home->parties[p->party - 1], 1 + p->skills[CIV_SKILL_POLITICS] / 25);
        skill(p, CIV_SKILL_POLITICS, 1);
        return true;
    case CIV_OP_OFFICE: {
        if (p->office >= 4) NO("You already hold the highest local office");
        int next = p->office + 1;
        if (p->reputation < 20 + next * 15) NO("You need more reputation for this office");
        if (p->skills[CIV_SKILL_POLITICS] < next * 10) NO("You need more political skill for this office");
        PAY(me, 300u * (uint32_t)next);
        int bonus = p->party ? home->parties[p->party - 1] / 3 : 0;
        if ((int)rnd(c, 100) < 40 + bonus + p->skills[CIV_SKILL_POLITICS] / 2) {
            p->office = (uint8_t)next;
            news(c, "%.20s was elected %s in %s.", m->name, og_civ_office(next), home->name);
        }
        return true;
    }
    case CIV_OP_PENSION:
        p->pension = !p->pension;
        return true;
    case CIV_OP_PROPOSE:
        if (!target_ok) NO("Choose another player");
        if (p->married || c->players[a->target].married) NO("One of you is already married");
        c->players[a->target].proposal = (uint8_t)(actor + 1);
        return true;
    case CIV_OP_ACCEPT: {
        if (!p->proposal || p->proposal > w->member_count) NO("Nobody has proposed to you");
        int o = p->proposal - 1;
        CivPlayer *q = &c->players[o];
        p->proposal = 0;
        if (p->married || q->married) NO("One of you is already married");
        p->married = q->married = 1;
        p->spouse_player = (uint8_t)(o + 1);
        q->spouse_player = (uint8_t)(actor + 1);
        p->partner = q->citizenship;
        q->partner = p->citizenship;
        news(c, "%.20s and %.20s got married.", m->name, w->members[o].name);
        return true;
    }
    case CIV_OP_TREATY: {
        RULER();
        if (a->x < 0 || a->x >= 5) NO("Unknown treaty");
        if (in_treaty(c, me, a->x)) NO("You are already part of such a treaty");
        for (int i = 0; i < CIV_TREATIES; i++) {
            if (c->treaties[i].active) continue;
            TREASURY(5000);
            c->treaties[i] = (CivTreaty){1, (uint8_t)a->x, (uint8_t)me, (uint16_t)(1u << me), 90};
            news(c, "%s proposed a %s.", home->name, og_civ_treaty(a->x));
            return true;
        }
        NO("Too many treaties are active");
    }
    case CIV_OP_TREATY_JOIN: case CIV_OP_TREATY_LEAVE: {
        RULER();
        if (a->x < 0 || a->x >= CIV_TREATIES || !c->treaties[a->x].active) NO("Unknown treaty");
        CivTreaty *t = &c->treaties[a->x];
        if (a->op == CIV_OP_TREATY_JOIN) {
            if (home->relation[t->proposer] == CIV_REL_WAR) NO("You are at war with the proposer");
            t->members |= (uint16_t)(1u << me);
        } else {
            t->members = (uint16_t)(t->members & ~(1u << me));
            if (!t->members) memset(t, 0, sizeof(*t));
        }
        return true;
    }
    case CIV_OP_MEDIA_BUY:
        if (a->x < 0 || a->x >= CIV_MEDIA) NO("Unknown outlet");
        if (c->media[a->x].owner != CIV_NONE) NO("That outlet already has an owner");
        PAY(c->media[a->x].country, 15000);
        c->media[a->x].owner = (uint8_t)actor;
        news(c, "%.20s bought %s.", m->name, c->media[a->x].name);
        return true;
    case CIV_OP_MEDIA_STANCE:
        if (a->x < 0 || a->x >= CIV_MEDIA || c->media[a->x].owner != actor) NO("You do not own that outlet");
        if (a->y < 0 || a->y > 3) NO("Unknown party");
        c->media[a->x].stance = (uint8_t)a->y;
        return true;
    case CIV_OP_ROUTE: {
        if (a->x < 0 || a->x >= OG_COUNTRIES || a->x == here || a->y < 0 || a->y >= CIV_GOODS) NO("Invalid trade route");
        int slot = -1, mine = 0;
        for (int i = 0; i < CIV_ROUTES; i++) {
            if (!c->routes[i].active) { if (slot < 0) slot = i; }
            else mine += c->routes[i].owner == actor;
        }
        if (slot < 0 || mine >= 4) NO("You cannot open more trade routes");
        PAY(here, 2000);
        c->routes[slot] = (CivRoute){1, (uint8_t)actor, (uint8_t)here, (uint8_t)a->x, (uint8_t)a->y,
                                     (uint16_t)OG_CLAMP(amt, 10u, 500u), 0};
        return true;
    }
    case CIV_OP_ROUTE_CLOSE:
        if (a->x < 0 || a->x >= CIV_ROUTES || !c->routes[a->x].active || c->routes[a->x].owner != actor) NO("That is not your route");
        memset(&c->routes[a->x], 0, sizeof(CivRoute));
        return true;
    case CIV_OP_ENERGY:
        RULER(); TREASURY(8000);
        home->energy_mix = adj(home->energy_mix, 8);
        return true;
    case CIV_OP_SPACE:
        RULER();
        if (home->tech < 50) NO("A space program needs 50 technology");
        TREASURY(15000);
        home->space = adj(home->space, 10);
        if (home->space == 100) news(c, "%s landed astronauts on the moon.", home->name);
        return true;
    case CIV_OP_NAVY:
        RULER(); TREASURY(8000);
        home->navy = adj(home->navy, 8);
        return true;
    case CIV_OP_AIRFORCE:
        RULER(); TREASURY(8000);
        home->airforce = adj(home->airforce, 8);
        return true;
    case CIV_OP_AIRSTRIKE: {
        RULER();
        if (a->x < 0 || a->x >= OG_COUNTRIES || home->relation[a->x] != CIV_REL_WAR) NO("Choose a country you are at war with");
        if (home->airforce < 20) NO("Your air force is too weak");
        TREASURY(5000);
        CivCountry *f = &c->countries[a->x];
        if (home->airforce + (int)rnd(c, 40) > f->airforce + (int)rnd(c, 40)) {
            f->army = subm(f->army, 300);
            f->infrastructure = adj(f->infrastructure, -4);
            news(c, "%s struck targets in %s.", home->name, f->name);
        } else home->airforce = adj(home->airforce, -5);
        return true;
    }
    case CIV_OP_GIFT_GOODS: {
        if (!target_ok) NO("Choose another player");
        if (a->x < 0 || a->x >= CIV_GOODS || !amt || amt > p->goods[a->x]) NO("You do not have those goods");
        CivPlayer *q = &c->players[a->target];
        if (q->goods[a->x] + amt > 5000) NO("They cannot carry that much");
        p->goods[a->x] = (uint16_t)(p->goods[a->x] - amt);
        q->goods[a->x] = (uint16_t)(q->goods[a->x] + amt);
        return true;
    }
    case CIV_OP_TRANSFER_COMPANY: {
        CivCompany *k = owned(c, actor, a->x);
        if (!k) NO("You do not own that company");
        if (!target_ok) NO("Choose another player");
        k->owner = (uint8_t)a->target;
        news(c, "%s was handed over to %.20s.", k->name, w->members[a->target].name);
        return true;
    }
    case CIV_OP_HIRE_PLAYER: {
        CivCompany *k = owned(c, actor, a->x);
        if (!k) NO("You do not own that company");
        if (!target_ok) NO("Choose another player");
        CivPlayer *q = &c->players[a->target];
        if (q->job != CIV_JOB_NONE) NO("That player already has a job");
        q->job = CIV_JOB_WORKER;
        q->employer = (uint8_t)a->x;
        q->rank = 0;
        return true;
    }
    case CIV_OP_FISH: {
        bool water = false;
        for (int i = 0; i < 8 && !water; i++) {
            double ang = i * .785398;
            water = og_world_height(w, m->x + cos(ang) * 6, m->z + sin(ang) * 6) < 0;
        }
        if (!water) NO("Stand next to a lake to fish");
        if (m->life.energy < 4) NO("You are too tired");
        m->life.energy -= 4;
        if (rnd(c, 3)) p->goods[CIV_FOOD] = (uint16_t)OG_MIN(5000, p->goods[CIV_FOOD] + 2);
        p->happiness = adj(p->happiness, 1);
        return true;
    }
    case CIV_OP_FORAGE:
        if (og_city_contains(m->x, m->z)) NO("Go to the countryside to forage");
        if (m->life.energy < 4) NO("You are too tired");
        m->life.energy -= 4;
        amt = 1 + rnd(c, 2);
        p->goods[CIV_FOOD] = (uint16_t)OG_MIN(5000, p->goods[CIV_FOOD] + amt);
        return true;
    case CIV_OP_MERGE: {
        CivCompany *k = owned(c, actor, a->x), *o = owned(c, actor, a->y);
        if (!k || !o || k == o) NO("Choose two of your companies");
        if (k->industry != o->industry) NO("Only companies in the same industry can merge");
        k->cash = addm(k->cash, og_civ_convert(c, o->country, k->country, o->cash));
        k->workers = (uint16_t)OG_MIN(500, k->workers + o->workers);
        k->level = (uint8_t)OG_MIN(5, OG_MAX(k->level, o->level) + 1);
        k->research = OG_MAX(k->research, o->research);
        k->brand = OG_MAX(k->brand, o->brand);
        for (int i = 0; i < OG_MAX_MEMBERS; i++) {
            CivPlayer *q = &c->players[i];
            if (q->employer == a->y) q->employer = (uint8_t)a->x;
            for (int h = 0; h < CIV_HOLDINGS; h++)
                if (q->holding_company[h] == a->y) {
                    earn(q, o->country, (uint64_t)o->share_price * q->holding_shares[h]);
                    q->holding_company[h] = CIV_NONE; q->holding_shares[h] = 0;
                }
        }
        news(c, "%s merged with %s.", k->name, o->name);
        memset(o, 0, sizeof(*o));
        return true;
    }
    case CIV_OP_FRANCHISE: {
        CivCompany *k = owned(c, actor, a->x);
        if (!k) NO("You do not own that company");
        if (a->y < 0 || a->y >= OG_COUNTRIES || a->y == k->country) NO("Choose another country");
        int slot = free_company(c), mine = 0;
        for (int i = 0; i < CIV_COMPANIES; i++) mine += c->companies[i].active && c->companies[i].owner == actor;
        if (slot < 0 || mine >= 5) NO("You cannot open another branch");
        uint32_t cost = local(c, k->country, industries[k->industry].cost);
        if (k->cash <= cost) NO("The company needs more cash to expand abroad");
        k->cash -= cost;
        char name[CIV_NAME];
        snprintf(name, sizeof(name), "%.14s %.8s", k->name, c->countries[a->y].capital);
        make_company(c, slot, a->y, k->industry, (uint8_t)actor, name);
        c->companies[slot].cash = og_civ_convert(c, k->country, a->y, cost / 2);
        c->companies[slot].brand = k->brand / 2;
        return true;
    }
    case CIV_OP_SUPPLY: {
        CivCompany *k = owned(c, actor, a->x);
        if (!k) NO("You do not own that company");
        const Industry *ind = &industries[k->industry];
        if (ind->in_a < 0) NO("This company does not use raw materials");
        uint32_t given = 0;
        int8_t inputs[2] = {ind->in_a, ind->in_b};
        for (int q = 0; q < 2; q++) {
            if (inputs[q] < 0) continue;
            uint32_t qty = OG_MIN((uint32_t)p->goods[inputs[q]], OG_MAX(amt, 1u));
            p->goods[inputs[q]] = (uint16_t)(p->goods[inputs[q]] - qty);
            CivCountry *cn = &c->countries[k->country];
            cn->stock[inputs[q]] = OG_MIN(STOCK_MAX, cn->stock[inputs[q]] + qty);
            k->cash = addm(k->cash, (uint64_t)qty * cn->price[inputs[q]] / 2);
            given += qty;
        }
        if (!given) NO("You are not carrying this company's raw materials");
        return true;
    }
    case CIV_OP_CONVERT_ALL: {
        bool any = false;
        for (int i = 0; i < OG_COUNTRIES; i++) {
            if (i == here || !p->wallet[i]) continue;
            uint32_t got = og_civ_convert(c, i, here, p->wallet[i]);
            p->wallet[i] = 0;
            earn(p, here, got - got / 50);
            any = true;
        }
        if (!any) NO("You have no foreign currency");
        return true;
    }
    case CIV_OP_SELL_ALL: {
        CivCountry *cn = &c->countries[here];
        bool any = false;
        for (int g = 0; g < CIV_GOODS; g++) {
            uint32_t qty = p->goods[g];
            if (!qty) continue;
            earn(p, here, (uint64_t)og_civ_price(c, here, g) * qty * (85 + p->skills[CIV_SKILL_TRADE] / 10) / 100);
            cn->stock[g] = OG_MIN(STOCK_MAX, cn->stock[g] + qty);
            p->goods[g] = 0;
            any = true;
        }
        if (!any) NO("You have no goods to sell");
        return true;
    }
    case CIV_OP_TAXI: {
        if (m->life.driving) NO("Exit the car first");
        if (og_country_at(a->x, a->z) != here) NO("Taxis only drive within this country");
        double dist = hypot(a->x - m->x, a->z - m->z);
        if (dist > 3000) NO("That destination is too far");
        PAY(here, 5 + (uint32_t)(dist / 20));
        OgVec3 to = og_city_safe_position(w, (OgVec3){a->x, og_world_height(w, a->x, a->z), a->z});
        m->x = to.x; m->y = to.y; m->z = to.z;
        return true;
    }
    case CIV_OP_SITE_TRIP: {
        if (a->x < 0 || a->x >= OG_SITE_COUNT) NO("Unknown destination");
        if (m->life.driving) NO("Exit the car first");
        PAY(here, 20);
        OgSite s;
        og_site(here, a->x, &s);
        double x = s.x + s.half + 4, z = s.z;
        m->x = x; m->z = z; m->y = og_world_height(w, x, z);
        return true;
    }
    case CIV_OP_HOTEL:
        PAY(here, 40);
        m->life.energy = 100;
        p->health = adj(p->health, 20);
        p->hunger = adj(p->hunger, 30);
        return true;
    case CIV_OP_HURT:
        if (!amt || amt > 20) NO("Invalid injury");
        p->health = (uint8_t)OG_MAX(1, (int)p->health - (int)amt);
        return true;
    default:
        return life_apply(w, actor, a, reason);
    }
#undef PAY
#undef RULER
#undef TREASURY
}

static bool extra_validate(const OgCiv *c, int members) {
    if (c->climate > 100) return false;
    for (int i = 0; i < OG_COUNTRIES; i++) {
        const CivCountry *n = &c->countries[i];
        for (int k = 0; k < 3; k++) if (n->parties[k] > 100) return false;
        if (n->ruling_party < 1 || n->ruling_party > 3 || n->energy_mix > 100 || n->space > 100 ||
            n->navy > 100 || n->airforce > 100) return false;
    }
    for (int i = 0; i < members; i++) {
        const CivPlayer *p = &c->players[i];
        if (!p->active) continue;
        if (p->degree > 4 || p->hunger > 100 || p->credit > 100 || p->party > 3 || p->office > 4 ||
            p->pension > 1 || p->pension_fund > MONEY_MAX || p->spouse_player > members || p->proposal > members) return false;
    }
    for (int i = 0; i < CIV_TREATIES; i++) {
        const CivTreaty *t = &c->treaties[i];
        if (t->active > 1) return false;
        if (t->active && (t->kind >= 5 || t->proposer >= OG_COUNTRIES || !t->members || t->members >= (1 << OG_COUNTRIES))) return false;
    }
    for (int i = 0; i < CIV_MEDIA; i++) {
        const CivMedia *md = &c->media[i];
        if (!member_ref(md->owner, members) || md->country >= OG_COUNTRIES || md->audience > 100 ||
            md->stance > 3 || !name_ok(md->name)) return false;
    }
    for (int i = 0; i < CIV_ROUTES; i++) {
        const CivRoute *r = &c->routes[i];
        if (r->active > 1) return false;
        if (r->active && (r->owner >= members || r->from >= OG_COUNTRIES || r->to >= OG_COUNTRIES ||
                          r->good >= CIV_GOODS || r->volume > 500)) return false;
    }
    return true;
}

static void extra_serialize(Ser *s, OgCiv *c) {
    s8(s, &c->climate);
    for (int i = 0; i < OG_COUNTRIES; i++) {
        CivCountry *n = &c->countries[i];
        sbytes(s, n->parties, 3);
        s8(s, &n->ruling_party); s8(s, &n->energy_mix); s8(s, &n->space); s8(s, &n->navy); s8(s, &n->airforce);
        s16(s, &n->index);
    }
    for (int i = 0; i < OG_MAX_MEMBERS; i++) {
        CivPlayer *p = &c->players[i];
        if (!p->active) continue;
        uint8_t *b[] = {&p->degree, &p->hunger, &p->credit, &p->party, &p->office, &p->medals, &p->pension,
                        &p->spouse_player, &p->proposal};
        for (size_t k = 0; k < OG_ARRAY_LEN(b); k++) s8(s, b[k]);
        s32(s, &p->pension_fund); s16(s, &p->contracts);
    }
    for (int i = 0; i < CIV_TREATIES; i++) {
        CivTreaty *t = &c->treaties[i];
        s8(s, &t->active);
        if (!t->active) continue;
        s8(s, &t->kind); s8(s, &t->proposer); s16(s, &t->members); s16(s, &t->days);
    }
    for (int i = 0; i < CIV_MEDIA; i++) {
        CivMedia *md = &c->media[i];
        s8(s, &md->owner); s8(s, &md->country); s8(s, &md->audience); s8(s, &md->stance);
        sstr(s, md->name, CIV_NAME);
    }
    for (int i = 0; i < CIV_ROUTES; i++) {
        CivRoute *r = &c->routes[i];
        s8(s, &r->active);
        if (!r->active) continue;
        s8(s, &r->owner); s8(s, &r->from); s8(s, &r->to); s8(s, &r->good);
        s16(s, &r->volume); s32(s, &r->profit);
    }
}
