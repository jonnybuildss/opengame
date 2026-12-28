/* Auctions, collectibles, holidays and personal well-being. */

const char *og_civ_collectible(int k) {
    static const char *const n[CIV_COLLECTIBLES] = {"Painting", "Sculpture", "Rare coin", "Antique vase",
                                                    "Vintage watch", "Fossil", "Manuscript", "Jewel"};
    return k >= 0 && k < CIV_COLLECTIBLES ? n[k] : "Collectible";
}
const char *og_civ_title(int k) {
    static const char *const n[] = {"Citizen", "Honored citizen", "Knight", "Baron", "Duke"};
    return k >= 0 && k < 5 ? n[k] : "Citizen";
}
const char *og_civ_holiday(int k) {
    static const char *const n[] = {"", "New Year", "Spring festival", "Midsummer", "Harvest day", "Winter lights"};
    return k >= 0 && k < 6 ? n[k] : "";
}

static void life_init(OgCiv *c) {
    for (int i = 0; i < CIV_COLLECTIBLES; i++) c->collectible_value[i] = 500 + rnd(c, 3000);
    c->holiday = 0;
}

static void life_day(OgWorld *w) {
    OgCiv *c = w->civ;
    uint32_t d = c->day % 120;
    c->holiday = d < 2 ? 1 : d >= 15 && d < 17 ? 2 : d >= 45 && d < 47 ? 3 : d >= 75 && d < 77 ? 4 : d >= 105 && d < 107 ? 5 : 0;
    if (c->holiday && (d == 0 || d == 15 || d == 45 || d == 75 || d == 105)) {
        news(c, "People around the world celebrate %s.", og_civ_holiday(c->holiday));
        for (int i = 0; i < OG_COUNTRIES; i++) c->countries[i].happiness = adj(c->countries[i].happiness, 3);
    }
    for (int i = 0; i < CIV_COLLECTIBLES; i++) {
        int change = (int)rnd(c, 7) - 3 + (c->cycle > 60 ? 1 : c->cycle < 40 ? -1 : 0);
        int64_t v = (int64_t)c->collectible_value[i] * (100 + change) / 100;
        c->collectible_value[i] = (uint32_t)OG_CLAMP(v, 100, 1000000);
    }
    for (int i = 0; i < CIV_AUCTIONS; i++) {
        CivAuction *au = &c->auctions[i];
        if (!au->active) {
            if (rnd(c, 6) == 0) {
                int item = (int)rnd(c, CIV_COLLECTIBLES);
                *au = (CivAuction){1, (uint8_t)item, CIV_NONE, 5, c->collectible_value[item] * 6 / 10};
            }
            continue;
        }
        if (au->bidder < w->member_count && rnd(c, 4) == 0 && au->bid < c->collectible_value[au->item] * 12 / 10) {
            CivPlayer *b = &c->players[au->bidder];
            b->wallet[0] = addm(b->wallet[0], au->bid);
            au->bidder = CIV_NONE;
            au->bid = addm(au->bid, au->bid / 10);
        }
        if (au->days) au->days--;
        if (!au->days) {
            if (au->bidder < w->member_count) {
                CivPlayer *b = &c->players[au->bidder];
                if (b->collection[au->item] < 99) b->collection[au->item]++;
                news(c, "%.20s won a %s at auction.", w->members[au->bidder].name, og_civ_collectible(au->item));
            }
            memset(au, 0, sizeof(*au));
        }
    }
    for (int i = 0; i < w->member_count; i++) {
        CivPlayer *p = &c->players[i];
        int delta = p->job ? 1 : -1;
        if (p->loan) delta++;
        if (p->home_style) delta--;
        if (p->pet) delta--;
        p->stress = adj(p->stress, delta);
        if (p->stress > 80) p->health = adj(p->health, -2);
        if (p->home_style && p->home < OG_COUNTRIES) p->happiness = adj(p->happiness, 1);
    }
}

static bool life_apply(OgWorld *w, int actor, const CivAction *a, const char **reason) {
    OgCiv *c = w->civ;
    OgMember *m = &w->members[actor];
    CivPlayer *p = &c->players[actor];
    int here = og_civ_player_country(w, actor);
    CivCountry *n = &c->countries[here];
    uint32_t amt = a->amount;
    switch (a->op) {
    case CIV_OP_BID: {
        if (a->x < 0 || a->x >= CIV_AUCTIONS || !c->auctions[a->x].active) NO("That auction has ended");
        CivAuction *au = &c->auctions[a->x];
        if (au->bidder == actor) NO("You already hold the highest bid");
        uint32_t bid = addm(au->bid, au->bid / 10 + 1);
        if (!spend(p, 0, bid)) NO("Not enough base currency for this bid");
        if (au->bidder < w->member_count) earn(&c->players[au->bidder], 0, au->bid);
        au->bidder = (uint8_t)actor;
        au->bid = bid;
        return true;
    }
    case CIV_OP_SELL_COLLECTIBLE:
        if (a->x < 0 || a->x >= CIV_COLLECTIBLES || !p->collection[a->x]) NO("You do not own that collectible");
        p->collection[a->x]--;
        earn(p, 0, c->collectible_value[a->x] * 9 / 10);
        return true;
    case CIV_OP_THERAPY:
        if (!spend(p, here, local(c, here, 50))) NO("Therapy costs 50");
        p->stress = adj(p->stress, -25);
        return true;
    case CIV_OP_DECORATE:
        if (p->home >= OG_COUNTRIES) NO("Buy a home first");
        if (p->home_style >= 5) NO("Your home is fully decorated");
        if (!spend(p, p->home, local(c, p->home, 400u * (p->home_style + 1u)))) NO("Not enough currency");
        p->home_style++;
        return true;
    case CIV_OP_CHARITY:
        if (!amt || !spend(p, here, amt)) NO("Not enough local currency");
        p->charity = (uint16_t)OG_MIN(60000u, (uint32_t)p->charity + amt / 100);
        n->health = adj(n->health, amt >= 500 ? 1 : 0);
        p->reputation = adj(p->reputation, amt >= 100 ? 1 : 0);
        p->stress = adj(p->stress, -2);
        return true;
    case CIV_OP_DUAL_CITIZEN:
        if (here == p->citizenship) NO("Travel to another country first");
        if (p->languages[here] < 60) NO("Learn the local language first");
        if (!spend(p, here, local(c, here, 1500))) NO("Dual citizenship costs 1500");
        p->citizenship2 = (uint8_t)(here + 1);
        return true;
    case CIV_OP_TITLE:
        if (p->title >= 4) NO("You hold the highest title");
        if (p->reputation < 40 + p->title * 15 || p->charity < 10 * (p->title + 1)) NO("You need more reputation and charity");
        p->title++;
        news(c, "%.20s was named %s.", m->name, og_civ_title(p->title));
        return true;
    case CIV_OP_HOLIDAY:
        if (!c->holiday) NO("There is no holiday today");
        if (p->cooldown >= 5) NO("You have done enough today");
        p->cooldown++;
        p->happiness = adj(p->happiness, 10);
        p->stress = adj(p->stress, -10);
        m->life.energy = adj(m->life.energy, 20);
        return true;
    case CIV_OP_SPONSOR: {
        CivCompany *k = owned(c, actor, a->x);
        if (!k) NO("You do not own that company");
        if (a->y < 0 || a->y >= CIV_TEAMS) NO("Unknown team");
        uint32_t cost = local(c, k->country, 1000);
        if (k->cash <= cost) NO("The company needs more cash");
        k->cash -= cost;
        k->brand = adj(k->brand, 15);
        c->teams[a->y].budget = addm(c->teams[a->y].budget, 1000);
        return true;
    }
    case CIV_OP_SELL_TEAM:
        if (a->x < 0 || a->x >= CIV_TEAMS || c->teams[a->x].owner != actor) NO("You do not own that team");
        earn(p, c->teams[a->x].country, local(c, c->teams[a->x].country, 8000 + c->teams[a->x].rating * 120u + c->teams[a->x].titles * 2000u));
        c->teams[a->x].owner = CIV_NONE;
        return true;
    case CIV_OP_SELL_CAR:
        if (!p->car_model) NO("You do not own a car");
        earn(p, here, local(c, here, (1000u << (p->car_model - 1)) / 2));
        p->car_model = 0;
        return true;
    case CIV_OP_SELL_MEDIA:
        if (a->x < 0 || a->x >= CIV_MEDIA || c->media[a->x].owner != actor) NO("You do not own that outlet");
        earn(p, c->media[a->x].country, local(c, c->media[a->x].country, 5000 + c->media[a->x].audience * 100u));
        c->media[a->x].owner = CIV_NONE;
        c->media[a->x].stance = 0;
        return true;
    case CIV_OP_RENAME_COMPANY: {
        CivCompany *k = owned(c, actor, a->x);
        if (!k) NO("You do not own that company");
        if (!a->text || !a->text[0]) NO("Enter a new name");
        snprintf(k->name, sizeof(k->name), "%.23s", a->text);
        clean(k->name, sizeof(k->name), "Company");
        return true;
    }
    case CIV_OP_WHOLESALE: {
        if (a->x < 0 || a->x >= CIV_COMPANIES || !c->companies[a->x].active) NO("Unknown company");
        CivCompany *k = &c->companies[a->x];
        const Industry *ind = &industries[k->industry];
        if (k->country != here) NO("Travel to that company's country");
        if (ind->in_a < 0 || !p->goods[ind->in_a]) NO("You have nothing this company needs");
        uint32_t qty = OG_MIN((uint32_t)p->goods[ind->in_a], OG_MAX(amt, 1u));
        uint64_t value = (uint64_t)qty * n->price[ind->in_a] * 95 / 100;
        if (value > k->cash) NO("The company cannot afford that much");
        k->cash -= (uint32_t)value;
        p->goods[ind->in_a] = (uint16_t)(p->goods[ind->in_a] - qty);
        n->stock[ind->in_a] = OG_MIN(STOCK_MAX, n->stock[ind->in_a] + qty);
        earn(p, here, value);
        skill(p, CIV_SKILL_TRADE, 1);
        return true;
    }
    case CIV_OP_LOBBY: {
        CivCountry *home = &c->countries[p->citizenship];
        if (a->x < 0 || a->x > 4) NO("Unknown law");
        if (home->ruler != CIV_NONE) NO("A player leads this country");
        if (!spend(p, p->citizenship, local(c, p->citizenship, 2000))) NO("Lobbying costs 2000");
        if ((int)rnd(c, 100) < 20 + p->skills[CIV_SKILL_POLITICS] / 2 + home->corruption / 2) {
            home->laws ^= (uint8_t)(1u << a->x);
            news(c, "%s changed its %s law after lobbying.", home->name, og_civ_law(a->x));
        }
        skill(p, CIV_SKILL_POLITICS, 2);
        return true;
    }
    case CIV_OP_PROTEST:
        if (p->cooldown >= 5) NO("You have done enough today");
        p->cooldown++;
        n->approval = adj(n->approval, -2);
        n->stability = adj(n->stability, -1);
        skill(p, CIV_SKILL_POLITICS, 1);
        if (rnd(c, 10) == 0) p->jail = 1;
        return true;
    case CIV_OP_AUDIT: {
        CivCompany *k = owned(c, actor, a->x);
        if (!k) NO("You do not own that company");
        if (!spend(p, k->country, local(c, k->country, 200))) NO("An audit costs 200");
        k->morale = adj(k->morale, 10);
        k->strike = 0;
        return true;
    }
    case CIV_OP_RETIRE:
        if (p->age < 50) NO("You can retire from age 50");
        if (p->job == CIV_JOB_OFFICIAL) NO("Resign from office first");
        p->job = CIV_JOB_NONE;
        p->employer = CIV_NONE;
        earn(p, p->citizenship, p->pension_fund);
        p->pension_fund = 0;
        p->pension = 0;
        p->stress = 0;
        return true;
    case CIV_OP_INHERIT: {
        if (!p->children) NO("You have no children to succeed you");
        if (p->age < 60) NO("Your heir can take over once you are 60");
        p->age = 20;
        p->children--;
        p->education = 30;
        p->degree = 1;
        p->health = 100;
        p->fitness = 60;
        p->reputation /= 2;
        p->fame = 0;
        for (int s = 0; s < CIV_SKILLS; s++) p->skills[s] /= 3;
        news(c, "The heir of %.20s took over the family estate.", m->name);
        return true;
    }
    case CIV_OP_TEACH_CHILD:
        if (!p->children) NO("You have no children");
        if (!spend(p, here, local(c, here, 100))) NO("Schooling costs 100");
        n->education = adj(n->education, rnd(c, 4) == 0);
        p->happiness = adj(p->happiness, 3);
        return true;
    case CIV_OP_CABIN_REST:
        for (int i = 0; i < CIV_BUILDS; i++) {
            const CivBuild *b = &c->builds[i];
            if (b->active && b->owner == actor && b->kind == 0 && hypot(b->x - m->x, b->z - m->z) < 12) {
                if (m->life.energy >= 100) NO("You are already rested");
                m->life.energy = 100;
                p->stress = adj(p->stress, -5);
                return true;
            }
        }
        NO("Go to your cabin to rest");
    case CIV_OP_CONCERT:
        if (p->cooldown >= 5) NO("You have done enough today");
        if (p->art >= 5) {
            p->cooldown++;
            earn(p, here, local(c, here, 50 + p->fame * 3u));
            p->fame = adj(p->fame, 2);
        } else {
            if (!spend(p, here, local(c, here, 25))) NO("A ticket costs 25");
            p->cooldown++;
            p->happiness = adj(p->happiness, 8);
            p->stress = adj(p->stress, -8);
        }
        return true;
    case CIV_OP_MUSEUM:
        if (p->cooldown >= 5) NO("You have done enough today");
        if (!spend(p, here, local(c, here, 15))) NO("A museum ticket costs 15");
        p->cooldown++;
        p->education = adj(p->education, 2);
        p->languages[here] = adj(p->languages[here], 3);
        return true;
    case CIV_OP_EXHIBIT: {
        int items = 0;
        for (int i = 0; i < CIV_COLLECTIBLES; i++) items += p->collection[i];
        if (!items) NO("Collect some items at auction first");
        if (p->cooldown >= 5) NO("You have done enough today");
        p->cooldown++;
        earn(p, here, local(c, here, 20u * (uint32_t)OG_MIN(items, 20)));
        p->fame = adj(p->fame, 1);
        n->culture_level = adj(n->culture_level, 1);
        return true;
    }
    case CIV_OP_TOURNAMENT:
        if (p->cooldown >= 5) NO("You have done enough today");
        if (m->life.energy < 20) NO("You are too tired");
        if (!spend(p, here, local(c, here, 50))) NO("Entry costs 50");
        p->cooldown++;
        m->life.energy -= 20;
        skill(p, CIV_SKILL_SPORT, 3);
        if (p->skills[CIV_SKILL_SPORT] + p->fitness / 2 + (int)rnd(c, 50) > 75) {
            earn(p, here, local(c, here, 250));
            p->fame = adj(p->fame, 2);
            news(c, "%.20s won a tournament in %s.", m->name, n->capital);
        }
        return true;
    case CIV_OP_COACH:
        if (p->skills[CIV_SKILL_SPORT] < 40) NO("You need 40 athletics to coach");
        if (p->cooldown >= 5) NO("You have done enough today");
        p->cooldown++;
        c->teams[here].rating = adj(c->teams[here].rating, 1);
        earn(p, here, local(c, here, 60));
        return true;
    case CIV_OP_EMBASSY: case CIV_OP_LIBERATE: case CIV_OP_DISBAND: case CIV_OP_WAR_BONDS: case CIV_OP_VASSAL: {
        int me = p->citizenship;
        CivCountry *home = &c->countries[me];
        if (home->ruler != actor) NO("Only the head of state can do that");
        if (a->op == CIV_OP_DISBAND) {
            if (home->army < 1000) NO("The army is already small");
            home->army -= 500;
            home->approval = adj(home->approval, 1);
            return true;
        }
        if (a->op == CIV_OP_WAR_BONDS) {
            uint32_t raised = local(c, me, 20000);
            home->treasury = addm(home->treasury, raised);
            home->debt = addm(home->debt, raised + raised / 5);
            home->approval = adj(home->approval, -2);
            return true;
        }
        if (a->x < 0 || a->x >= OG_COUNTRIES || a->x == me) NO("Choose another country");
        CivCountry *o = &c->countries[a->x];
        if (a->op == CIV_OP_EMBASSY) {
            uint32_t cost = local(c, me, 3000);
            if (home->relation[a->x] == CIV_REL_WAR) NO("You are at war with that country");
            if (home->treasury < cost) NO("The treasury cannot afford this");
            home->treasury -= cost;
            home->opinion[a->x] = o->opinion[me] = adjo(home->opinion[a->x], 8);
            return true;
        }
        if (a->op == CIV_OP_LIBERATE) {
            bool any = false;
            for (int q = 0; q < CIV_PROVINCES; q++)
                if (o->provinces[q] == me) { o->provinces[q] = (uint8_t)a->x; any = true; }
            if (!any) NO("You hold none of that country's provinces");
            if (o->controller == me) o->controller = (uint8_t)a->x;
            home->opinion[a->x] = o->opinion[me] = adjo(home->opinion[a->x], 30);
            news(c, "%s returned territory to %s.", home->name, o->name);
            return true;
        }
        if (o->controller != me) NO("You must control that country first");
        if (o->stability < 30) NO("That country is too unstable to pay tribute");
        uint32_t tribute = o->treasury / 10;
        o->treasury -= tribute;
        home->treasury = addm(home->treasury, og_civ_convert(c, a->x, me, tribute));
        o->stability = adj(o->stability, -5);
        return true;
    }
    case CIV_OP_GOV_CONTRACT: {
        if (a->x < 0 || a->x >= CIV_GOODS || !amt || amt > p->goods[a->x]) NO("You do not have those goods");
        if (n->stock[a->x] > 1500) NO("The government has enough of those goods");
        uint64_t value = (uint64_t)n->price[a->x] * amt;
        if (value > n->treasury) NO("The government cannot pay for this");
        n->treasury -= (uint32_t)value;
        n->stock[a->x] = OG_MIN(STOCK_MAX, n->stock[a->x] + amt);
        p->goods[a->x] = (uint16_t)(p->goods[a->x] - amt);
        earn(p, here, value);
        p->reputation = adj(p->reputation, 1);
        return true;
    }
    case CIV_OP_IMPORT: {
        if (a->x < 0 || a->x >= OG_COUNTRIES || a->x == here || a->y < 0 || a->y >= CIV_GOODS || !amt) NO("Invalid import");
        CivCountry *o = &c->countries[a->x];
        if (n->relation[a->x] == CIV_REL_WAR || (n->sanctions & (1u << a->x))) NO("Trade with that country is blocked");
        if (o->stock[a->y] < amt) NO("That country does not have enough stock");
        if (p->goods[a->y] + amt > 5000) NO("You cannot carry that much");
        uint64_t foreign = (uint64_t)o->price[a->y] * amt;
        uint64_t cost = og_civ_convert(c, a->x, here, (uint32_t)OG_MIN(foreign, (uint64_t)MONEY_MAX));
        cost += cost * (15u + n->tariff) / 100;
        if (!spend(p, here, cost)) NO("Not enough local currency");
        o->stock[a->y] -= amt;
        p->goods[a->y] = (uint16_t)(p->goods[a->y] + amt);
        return true;
    }
    case CIV_OP_RECYCLE:
        if (p->goods[CIV_VEHICLES] < 1) NO("You need a vehicle to recycle");
        if (p->goods[CIV_STEEL] > 4990 || p->goods[CIV_ELECTRONICS] > 4990) NO("You cannot carry more");
        p->goods[CIV_VEHICLES]--;
        p->goods[CIV_STEEL]++;
        p->goods[CIV_ELECTRONICS]++;
        n->pollution = adj(n->pollution, -1);
        return true;
    case CIV_OP_INDEX_FUND: {
        if (!amt) NO("Choose an amount");
        int bought = 0;
        for (int i = 0; i < CIV_COMPANIES && bought < 4; i++) {
            CivCompany *k = &c->companies[i];
            if (!k->active || !k->listed || k->country != here) continue;
            CivAction sub = {CIV_OP_BUY_SHARES, i, 0, 0, amt, "", -1};
            const char *why = "";
            if (og_civ_apply(w, actor, &sub, &why)) bought++;
        }
        if (!bought) NO("Could not buy any local shares");
        return true;
    }
    case CIV_OP_BAILOUT: case CIV_OP_NATIONALIZE: case CIV_OP_PRIVATIZE: {
        int me = p->citizenship;
        CivCountry *home = &c->countries[me];
        if (home->ruler != actor) NO("Only the head of state can do that");
        if (a->x < 0 || a->x >= CIV_COMPANIES || !c->companies[a->x].active || c->companies[a->x].country != me)
            NO("Choose a company in your country");
        CivCompany *k = &c->companies[a->x];
        if (a->op == CIV_OP_BAILOUT) {
            uint32_t cost = local(c, me, 10000);
            if (home->treasury < cost) NO("The treasury cannot afford this");
            home->treasury -= cost;
            k->cash = addm(k->cash, cost);
            news(c, "%s bailed out %s.", home->name, k->name);
        } else if (a->op == CIV_OP_NATIONALIZE) {
            if (k->owner == CIV_NONE) NO("That company is not privately owned");
            uint32_t comp = k->cash / 2;
            if (home->treasury < comp) NO("The treasury cannot afford compensation");
            home->treasury -= comp;
            earn(&c->players[k->owner], me, comp);
            k->owner = CIV_NONE;
            k->listed = 1;
            home->approval = adj(home->approval, -3);
            news(c, "%s nationalized %s.", home->name, k->name);
        } else {
            if (k->owner != CIV_NONE) NO("That company is already private");
            home->treasury = addm(home->treasury, k->cash / 4);
            k->cash -= k->cash / 4;
            k->morale = adj(k->morale, -10);
            news(c, "%s sold a stake in %s.", home->name, k->name);
        }
        return true;
    }
    case CIV_OP_GUILD_PROJECT: case CIV_OP_GUILD_PAYOUT: case CIV_OP_GUILD_KICK: {
        if (p->guild >= CIV_GUILDS) NO("You are not in an organization");
        CivGuild *g = &c->guilds[p->guild];
        if (a->op == CIV_OP_GUILD_PROJECT) {
            if (p->cooldown >= 5) NO("You have done enough today");
            p->cooldown++;
            g->prestige = (uint16_t)OG_MIN(60000, g->prestige + 1);
            g->funds = addm(g->funds, local(c, g->country, 50));
            p->reputation = adj(p->reputation, 1);
            return true;
        }
        if (g->leader != actor) NO("Only the leader can do that");
        if (a->op == CIV_OP_GUILD_KICK) {
            if (a->target < 0 || a->target >= w->member_count || a->target == actor || c->players[a->target].guild != p->guild)
                NO("Choose another member");
            c->players[a->target].guild = CIV_NONE;
            return true;
        }
        int count = 0;
        for (int i = 0; i < w->member_count; i++) count += c->players[i].guild == p->guild;
        uint32_t share = g->funds / 2 / (uint32_t)OG_MAX(1, count);
        if (!share) NO("The organization has no funds");
        for (int i = 0; i < w->member_count; i++)
            if (c->players[i].guild == p->guild) { g->funds -= share; earn(&c->players[i], g->country, share); }
        return true;
    }
    default:
        NO("Unknown action");
    }
}

static bool life_validate(const OgCiv *c, int members) {
    if (c->holiday > 5) return false;
    for (int i = 0; i < CIV_COLLECTIBLES; i++) if (c->collectible_value[i] > 1000000) return false;
    for (int i = 0; i < CIV_AUCTIONS; i++) {
        const CivAuction *au = &c->auctions[i];
        if (au->active > 1) return false;
        if (au->active && (au->item >= CIV_COLLECTIBLES || !member_ref(au->bidder, members) || au->bid > MONEY_MAX)) return false;
    }
    for (int i = 0; i < members; i++) {
        const CivPlayer *p = &c->players[i];
        if (!p->active) continue;
        if (p->stress > 100 || p->home_style > 5 || p->citizenship2 > OG_COUNTRIES || p->title > 4) return false;
        for (int k = 0; k < CIV_COLLECTIBLES; k++) if (p->collection[k] > 99) return false;
    }
    return true;
}

static void life_serialize(Ser *s, OgCiv *c) {
    s8(s, &c->holiday);
    for (int i = 0; i < CIV_COLLECTIBLES; i++) s32(s, &c->collectible_value[i]);
    for (int i = 0; i < CIV_AUCTIONS; i++) {
        CivAuction *au = &c->auctions[i];
        s8(s, &au->active);
        if (!au->active) continue;
        s8(s, &au->item); s8(s, &au->bidder); s8(s, &au->days); s32(s, &au->bid);
    }
    for (int i = 0; i < OG_MAX_MEMBERS; i++) {
        CivPlayer *p = &c->players[i];
        if (!p->active) continue;
        sbytes(s, p->collection, CIV_COLLECTIBLES);
        s8(s, &p->stress); s8(s, &p->home_style); s16(s, &p->charity); s8(s, &p->citizenship2); s8(s, &p->title);
    }
}
