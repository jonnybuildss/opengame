#include "app.h"
#include "og/civ.h"
#include "../rendering/city_render.h"
#include <stdarg.h>


static const char *const pages[P_COUNT] = {
    "World", "Profile", "Bank and currency", "Markets", "Jobs and contracts", "My companies",
    "Stock exchange", "Countries and travel", "Government", "Military and war", "Sports",
    "Society and culture", "Property and vehicles", "Gathering and manufacturing",
    "Player trading", "World news",
    "Careers", "Family", "Lifestyle", "Organizations", "Real estate", "Bonds and takeovers",
    "Leisure and games", "Underworld", "National projects", "Milestones", "Construction",
    "Politics", "Trade routes", "Media", "International affairs", "Other players", "World statistics", "Guide", "Auctions and collections"
};

static const uint32_t colors[OG_COUNTRIES] = {
    0x4f8fd8, 0xd8644f, 0x5fb36a, 0xd8b24f, 0x9a6ad8, 0x4fc2c2, 0xd87fb0, 0xe08a3c, 0x8a9a5b
};

static char buf[512];
static const char *F(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    return buf;
}

static int me_index(App *a) {
    OgWorld *w = a->session ? og_session_world(a->session) : NULL;
    OgMember *m = city_member(a);
    return w && m ? (int)(m - w->members) : -1;
}

static bool send_full(App *a, uint8_t op, int x, int y, uint32_t amount, const char *text, int target) {
    if (!a->session) return false;
    OgAction act;
    memset(&act, 0, sizeof(act));
    act.type = OG_ACT_CIV;
    act.material = op;
    act.x = x;
    act.y = y;
    act.amount = amount;
    if (text) og_copy(act.text, sizeof(act.text), text);
    OgWorld *w = og_session_world(a->session);
    if (target >= 0 && w && target < w->member_count) memcpy(act.target, w->members[target].key, 32);
    if (a->player_ready && !a->civ.travel_to)
        og_session_move(a->session, a->body.position, a->city.driving ? a->city.car_yaw : a->yaw, a->pitch);
    bool ok = og_session_action(a->session, &act);
    if (!ok) {
        const char *s = og_session_status(a->session);
        app_notice(a, "%.180s", s && *s ? s : "That action is not available.");
        cl_audio_play(&a->audio, CL_SND_ERROR, .4f, 0);
    } else cl_audio_play(&a->audio, CL_SND_CLICK, .3f, 0);
    return ok;
}

bool civ_send(App *a, uint8_t op, int x, int y, uint32_t amount) {
    return send_full(a, op, x, y, amount, NULL, -1);
}

void civ_open(App *a, int page) {
    a->civ.page = OG_CLAMP(page, 0, P_COUNT - 1);
    a->civ.country = og_country_at(a->body.position.x, a->body.position.z);
    app_screen(a, SCR_CIV);
}

static void go(App *a, int page) {
    a->civ.page = page;
    a->ui.focus = 0;
    a->ui.scroll = 0;
}

static void pick(App *a, const char *label, int *v, int count, const char *shown) {
    int d = ui_choice(a, label, shown);
    if (d && count > 0) *v = ((*v + d) % count + count) % count;
}

static uint32_t quantity(App *a) {
    static const uint32_t q[] = {1, 5, 10, 25, 50, 100, 250, 500, 1000, 5000, 10000};
    int n = (int)OG_ARRAY_LEN(q);
    a->civ.quantity = OG_CLAMP(a->civ.quantity, 0, n - 1);
    char s[16];
    snprintf(s, sizeof(s), "%u", (unsigned)q[a->civ.quantity]);
    pick(a, "Amount", &a->civ.quantity, n, s);
    return q[a->civ.quantity];
}

static void money(char *out, size_t cap, const OgCiv *c, int country, uint32_t v) {
    snprintf(out, cap, "%u %s", (unsigned)v, c->countries[country].code);
}

static uint32_t cost_of(const OgCiv *c, int country, uint32_t base) {
    uint64_t v = (uint64_t)base * 1000 / OG_MAX(1, c->countries[country].rate);
    return v ? (uint32_t)v : 1;
}

static bool act(App *a, const char *label, uint8_t op, int x, int y, uint32_t amount) {
    if (!ui_button(a, label)) return false;
    civ_send(a, op, x, y, amount);
    return true;
}

static void waypoint(App *a, double x, double z, const char *name) {
    OgWorld *w = og_session_world(a->session);
    a->city.waypoint = true;
    a->city.waypoint_pos = (OgVec3){x, og_world_height(w, x, z), z};
    og_copy(a->city.waypoint_name, sizeof(a->city.waypoint_name), name);
    app_screen(a, SCR_PLAY);
}

static void next_company(OgCiv *c, int *idx, int d, int country, int owner, bool listed) {
    for (int k = 1; k <= CIV_COMPANIES; k++) {
        int i = ((*idx + d * k) % CIV_COMPANIES + CIV_COMPANIES) % CIV_COMPANIES;
        CivCompany *co = &c->companies[i];
        if (!co->active) continue;
        if (country >= 0 && co->country != country) continue;
        if (owner >= 0 && co->owner != owner) continue;
        if (listed && !co->listed) continue;
        *idx = i;
        return;
    }
}

static CivCompany *company_picker(App *a, OgCiv *c, int country, int owner, bool listed) {
    int *idx = &a->civ.company;
    *idx = OG_CLAMP(*idx, 0, CIV_COMPANIES - 1);
    CivCompany *co = &c->companies[*idx];
    if (!co->active || (country >= 0 && co->country != country) || (owner >= 0 && co->owner != owner) ||
        (listed && !co->listed)) next_company(c, idx, 1, country, owner, listed);
    co = &c->companies[*idx];
    if (!co->active || (country >= 0 && co->country != country) || (owner >= 0 && co->owner != owner) ||
        (listed && !co->listed)) return NULL;
    int d = ui_choice(a, "Company", co->name);
    if (d) next_company(c, idx, d, country, owner, listed);
    co = &c->companies[*idx];
    CivCountry *n = &c->countries[co->country];
    ui_label(a, F("%s in %s, level %u", og_civ_industry(co->industry), n->name, co->level));
    ui_label(a, F("Workers %u, wage %u, morale %u%%", co->workers, co->wage, co->morale));
    ui_label(a, F("Cash %u %s, daily profit %u", (unsigned)co->cash, n->code, (unsigned)co->profit));
    if (co->owner < OG_MAX_MEMBERS) {
        OgWorld *w = og_session_world(a->session);
        if (co->owner < w->member_count) ui_label(a, F("Owned by %.20s", w->members[co->owner].name));
    }
    if (co->strike) ui_label_color(a, "Workers are on strike.", 0xff8080);
    int out = og_civ_industry_output(co->industry);
    if (out >= 0) ui_label(a, F("Produced %u %s today", co->output, og_civ_good(out)));
    return co;
}

static void country_summary(App *a, OgCiv *c, int i) {
    CivCountry *n = &c->countries[i];
    ui_label_color(a, F("%s - %s", n->name, og_civ_government(n->government)), colors[i]);
    ui_label(a, F("Capital %s, led by %s", n->capital, n->leader));
    ui_label(a, F("Culture: %s. Language: %s", n->culture, n->language));
    ui_label(a, F("Population %u, army %u", (unsigned)n->population, (unsigned)n->army));
    ui_label(a, F("Treasury %u %s, debt %u", (unsigned)n->treasury, n->code, (unsigned)n->debt));
    ui_label(a, F("Output today %u, tax %u%%, tariff %u%%", (unsigned)n->gdp, n->tax, n->tariff));
    ui_label(a, F("Inflation %.1f%%, unemployment %.1f%%, interest %u%%",
                  n->inflation / 10.0, n->unemployment / 10.0, n->interest));
    ui_label(a, F("Stability %u, approval %u, crime %u", n->stability, n->approval, n->crime));
    ui_label(a, F("Education %u, health %u, technology %u", n->education, n->health, n->tech));
    ui_label(a, F("Infrastructure %u, culture %u, weather %s", n->infrastructure, n->culture_level,
                  og_civ_weather(n->weather)));
    ui_label(a, F("Happiness %u, tourism %u, pollution %u, corruption %u", n->happiness, n->tourism,
                  n->pollution, n->corruption));
    ui_label(a, F("Faith: %s. Specialty: %s", og_civ_religion(n->religion), og_civ_industry(i % CIV_IND_DEFENSE)));
    if (n->epidemic) ui_label_color(a, "An epidemic is spreading here.", 0xff8080);
    if (n->controller != i) ui_label_color(a, F("Occupied by %s", c->countries[n->controller].name), 0xff8080);
}

static void activity_start(App *a, int kind);
static void soccer_start(App *a);
static void battle_start(App *a);

void civ_menu(App *a) {
    OgWorld *w = a->session ? og_session_world(a->session) : NULL;
    int me = me_index(a);
    if (!w || me < 0 || !w->civ || !w->civ->rng) { app_screen(a, a->session ? SCR_PLAY : SCR_MAIN); return; }
    OgCiv *c = w->civ;
    CivPlayer *p = &c->players[me];
    OgMember *m = &w->members[me];
    if (!p->active) {
        ui_panel(a, "World");
        ui_label(a, "Joining the world economy...");
        if (ui_button(a, "Join")) civ_send(a, CIV_OP_JOIN, 0, 0, 0);
        if (ui_button(a, "Close")) app_screen(a, SCR_PLAY);
        return;
    }
    int here = og_country_at(m->x, m->z);
    CivCountry *n = &c->countries[here];
    CivCountry *home = &c->countries[p->citizenship];
    CivUI *u = &a->civ;
    char cash[40];
    money(cash, sizeof(cash), c, here, p->wallet[here]);

    ui_panel(a, pages[OG_CLAMP(u->page, 0, P_COUNT - 1)]);
    ui_label_color(a, F("Day %u in %s   |   %s", (unsigned)c->day, n->name, cash), 0x8de3a5);
    if (p->jail) {
        ui_label_color(a, F("You are in jail for %u more days.", p->jail), 0xff8080);
        if (act(a, "Pay the fine", CIV_OP_PAY_FINE, 0, 0, 0)) return;
    }
    if (u->page != P_HOME && ui_button(a, "Back")) { go(a, P_HOME); return; }

    switch (u->page) {
    case P_HOME: {
        static const struct { const char *group; int page; } menu[] = {
            {"You", P_GUIDE}, {NULL, P_PROFILE}, {NULL, P_FAMILY}, {NULL, P_LIFESTYLE}, {NULL, P_GOALS},
            {"Money and work", P_BANK}, {NULL, P_MARKET}, {NULL, P_WORK}, {NULL, P_CAREER},
            {NULL, P_BUSINESS}, {NULL, P_STOCKS}, {NULL, P_FINANCE}, {NULL, P_AUCTION}, {NULL, P_ROUTES}, {NULL, P_TRADE},
            {NULL, P_PROPERTY}, {NULL, P_REALTY}, {NULL, P_CRAFT}, {NULL, P_BUILD},
            {"Nations", P_COUNTRIES}, {NULL, P_GOVERNMENT}, {NULL, P_POLITICS}, {NULL, P_STATE},
            {NULL, P_WORLD}, {NULL, P_WAR}, {NULL, P_NEWS}, {NULL, P_STATS}, {NULL, P_MEDIA},
            {"Society", P_SOCIETY}, {NULL, P_GUILD}, {NULL, P_SPORTS}, {NULL, P_LEISURE},
            {NULL, P_CRIME}, {NULL, P_PLAYERS}
        };
        for (size_t i = 0; i < OG_ARRAY_LEN(menu); i++) {
            if (menu[i].group) ui_label_color(a, menu[i].group, 0xffd96b);
            if (ui_button(a, pages[menu[i].page])) { go(a, menu[i].page); return; }
        }
        break;
    }

    case P_PROFILE:
        ui_label(a, F("Citizen of %s", home->name));
        ui_label(a, F("Job: %s, rank %u", og_civ_job(p->job), p->rank));
        ui_label(a, F("Net worth: %u", (unsigned)og_civ_net_worth(w, me)));
        ui_label(a, F("Health %u%%, reputation %u, education %u", p->health, p->reputation, p->education));
        ui_label(a, F("Friends %u, contracts completed %u", p->friends, p->achievements));
        ui_label(a, F("Battles won %u, goals scored %u", p->kills, p->goals));
        if (p->partner < OG_COUNTRIES) ui_label(a, F("Partner from %s", c->countries[p->partner].capital));
        if (p->wanted) ui_label_color(a, F("Wanted level %u", p->wanted), 0xff8080);
        for (int s = 0; s < CIV_SKILLS; s++) ui_label(a, F("%s: %u", og_civ_skill(s), p->skills[s]));
        ui_label(a, F("Food %u%%, credit score %u, degree %s", p->hunger, p->credit, og_civ_degree(p->degree)));
        if (act(a, "Eat a meal", CIV_OP_EAT, 0, 0, 0)) return;
        if (p->degree < 4 && act(a, F("Earn a %s", og_civ_degree(p->degree + 1)), CIV_OP_DEGREE, 0, 0, 0)) return;
        ui_label(a, F("Pension fund %u %s", (unsigned)p->pension_fund, home->code));
        if (act(a, p->pension ? "Stop pension contributions" : "Start a pension", CIV_OP_PENSION, 0, 0, 0)) return;
        if (act(a, "Get medical treatment", CIV_OP_HEAL, 0, 0, 0)) return;
        if (p->wanted && act(a, "Pay off your fine", CIV_OP_PAY_FINE, 0, 0, 0)) return;
        break;

    case P_BANK: {
        uint32_t q = quantity(a);
        for (int i = 0; i < OG_COUNTRIES; i++)
            if (p->wallet[i]) ui_label(a, F("%s: %u %s", c->countries[i].currency, (unsigned)p->wallet[i], c->countries[i].code));
        ui_label(a, F("Savings %u %s, loan %u, interest %u%%", (unsigned)p->savings, home->code,
                      (unsigned)p->loan, home->interest));
        if (act(a, F("Deposit $%u cash", (unsigned)OG_MIN(q, m->life.cash)), CIV_OP_DEPOSIT, 0, 0, OG_MIN(q, m->life.cash))) return;
        if (act(a, "Withdraw cash", CIV_OP_WITHDRAW, 0, 0, q)) return;
        if (act(a, "Put into savings", CIV_OP_SAVE, 0, 0, q)) return;
        if (act(a, "Take out of savings", CIV_OP_UNSAVE, 0, 0, OG_MIN(q, p->savings))) return;
        if (act(a, "Borrow", CIV_OP_BORROW, 0, 0, q)) return;
        if (act(a, "Repay loan", CIV_OP_REPAY, 0, 0, q)) return;
        u->country = OG_CLAMP(u->country, 0, OG_COUNTRIES - 1);
        pick(a, "Exchange into", &u->country, OG_COUNTRIES, c->countries[u->country].code);
        ui_label(a, F("%u %s = %u %s", (unsigned)q, n->code,
                      (unsigned)og_civ_convert(c, here, u->country, q), c->countries[u->country].code));
        if (act(a, "Exchange currency", CIV_OP_EXCHANGE, here, u->country, q)) return;
        if (act(a, F("Convert all foreign money into %s", n->code), CIV_OP_CONVERT_ALL, 0, 0, 0)) return;
        for (int i = 0; i < OG_COUNTRIES; i++) {
            if (i == here || !p->wallet[i]) continue;
            if (act(a, F("Convert %s into %s", c->countries[i].code, n->code), CIV_OP_EXCHANGE, i, here,
                    OG_MIN(q, p->wallet[i]))) return;
        }
        break;
    }

    case P_MARKET: {
        uint32_t q = quantity(a);
        pick(a, "Goods", &u->good, CIV_GOODS, og_civ_good(u->good));
        ui_label(a, F("Price %u %s, stock %u, you hold %u", (unsigned)og_civ_price(c, here, u->good), n->code,
                      (unsigned)n->stock[u->good], p->goods[u->good]));
        int best = here;
        for (int i = 0; i < OG_COUNTRIES; i++)
            if ((uint32_t)c->countries[i].price[u->good] * c->countries[i].rate >
                (uint32_t)c->countries[best].price[u->good] * c->countries[best].rate) best = i;
        ui_label(a, F("Highest price: %s", c->countries[best].name));
        if (act(a, "Buy", CIV_OP_BUY, u->good, 0, q)) return;
        if (act(a, "Sell", CIV_OP_SELL, u->good, 0, OG_MIN(q, (uint32_t)p->goods[u->good]))) return;
        if (act(a, "Sell all goods", CIV_OP_SELL_ALL, 0, 0, 0)) return;
        if (n->stock[u->good] <= 1500 && act(a, "Fulfill a government contract", CIV_OP_GOV_CONTRACT, u->good, 0,
                                              OG_MIN(q, (uint32_t)p->goods[u->good]))) return;
        u->country = OG_CLAMP(u->country, 0, OG_COUNTRIES - 1);
        pick(a, "Import from", &u->country, OG_COUNTRIES, c->countries[u->country].name);
        if (act(a, "Import these goods", CIV_OP_IMPORT, u->country, u->good, q)) return;
        ui_label(a, "Food price over the last 24 days");
        {
            AppUI *ui = &a->ui;
            uint16_t hi = 1;
            for (int i = 0; i < CIV_HISTORY; i++) hi = OG_MAX(hi, n->price_history[i]);
            int bw = OG_MAX(1, ui->width / CIV_HISTORY);
            for (int i = 0; i < CIV_HISTORY; i++) {
                int bh = n->price_history[CIV_HISTORY - 1 - i] * 40 / hi;
                ui_rect(ui, ui->x + i * bw, ui->y + 40 - bh, OG_MAX(1, bw - 1), bh, 0x65c3df, 256);
            }
            ui->y += 48;
        }
        for (int g = 0; g < CIV_GOODS; g++)
            ui_label(a, F("%s  %u %s  (held %u)", og_civ_good(g), (unsigned)og_civ_price(c, here, g), n->code, p->goods[g]));
        break;
    }

    case P_WORK: {
        ui_label(a, F("Current job: %s", og_civ_job(p->job)));
        if (p->job != CIV_JOB_NONE) {
            if (act(a, "Work a shift", CIV_OP_WORK, 0, 0, 0)) return;
            if (act(a, "Quit job", CIV_OP_QUIT, 0, 0, 0)) return;
        }
        if (company_picker(a, c, here, -1, false)) {
            if (act(a, "Apply for a job here", CIV_OP_TAKE_JOB, u->company, 0, 0)) return;
            if (act(a, "Sell raw materials to this company", CIV_OP_WHOLESALE, u->company, 0, 50)) return;
        }
        ui_label_color(a, "Contracts", 0xffffff);
        if (!p->quest) {
            if (act(a, "Take a contract", CIV_OP_QUEST, 0, 0, 0)) return;
        } else {
            const char *what = p->quest == 1 ? og_civ_good(p->quest_target) :
                               p->quest == 2 ? c->countries[p->quest_target].name :
                               p->quest == 6 ? c->countries[p->quest_target].language : "";
            ui_label(a, F("%s %s (%u %s). Reward %u", og_civ_quest(p->quest), what,
                          p->quest_amount, p->quest == 6 ? "% fluency needed" : "remaining", (unsigned)p->quest_reward));
            if (act(a, "Complete contract", CIV_OP_QUEST_DONE, 0, 0, 0)) return;
            if (act(a, "Abandon contract", CIV_OP_QUEST_DROP, 0, 0, 0)) return;
        }
        if (act(a, "Study", CIV_OP_STUDY, 0, 0, 0)) return;
        break;
    }

    case P_BUSINESS: {
        CivCompany *co = company_picker(a, c, -1, me, false);
        if (co) {
            uint32_t q = quantity(a);
            int i = u->company;
            if (act(a, "Invest", CIV_OP_INVEST, i, 0, q)) return;
            if (act(a, "Take dividend", CIV_OP_DIVIDEND, i, 0, q)) return;
            if (act(a, "Hire 10 workers", CIV_OP_HIRE, i, 0, 0)) return;
            if (act(a, "Lay off 10 workers", CIV_OP_FIRE, i, 0, 0)) return;
            if (act(a, "Raise wages", CIV_OP_WAGE, i, 1, 0)) return;
            if (act(a, "Cut wages", CIV_OP_WAGE, i, -1, 0)) return;
            if (act(a, "Upgrade company", CIV_OP_UPGRADE, i, 0, 0)) return;
            if (!co->listed && act(a, "List on the stock exchange", CIV_OP_LIST, i, 0, 0)) return;
            if (act(a, "Supply raw materials you carry", CIV_OP_SUPPLY, i, 0, q)) return;
            if (act(a, "Hold a staff meeting", CIV_OP_AUDIT, i, 0, 0)) return;
            for (int j = 0; j < CIV_COMPANIES; j++)
                if (j != i && c->companies[j].active && c->companies[j].owner == me && c->companies[j].industry == co->industry &&
                    act(a, F("Merge with %s", c->companies[j].name), CIV_OP_MERGE, i, j, 0)) return;
            u->country = OG_CLAMP(u->country, 0, OG_COUNTRIES - 1);
            pick(a, "Branch location", &u->country, OG_COUNTRIES, c->countries[u->country].name);
            if (act(a, "Open a branch abroad", CIV_OP_FRANCHISE, i, u->country, 0)) return;
            if (act(a, "Close company", CIV_OP_CLOSE, i, 0, 0)) return;
        }
        ui_label_color(a, "Found a new company", 0xffffff);
        static const uint32_t costs[CIV_IND_COUNT] = {800, 700, 1200, 1500, 2500, 1500, 4000, 6000, 3000, 5000, 1000, 5000};
        pick(a, "Industry", &u->industry, CIV_IND_COUNT, og_civ_industry(u->industry));
        ui_field(a, "Company name", u->name, sizeof(u->name), false);
        if (co && ui_button(a, "Rename the selected company")) { send_full(a, CIV_OP_RENAME_COMPANY, u->company, 0, 0, u->name, -1); return; }
        if (ui_button(a, F("Found for %u %s", (unsigned)cost_of(c, here, costs[u->industry]), n->code))) {
            send_full(a, CIV_OP_FOUND, u->industry, 0, 0, u->name, -1);
            return;
        }
        break;
    }

    case P_STOCKS: {
        uint32_t q = quantity(a);
        CivCompany *co = company_picker(a, c, -1, -1, true);
        if (co) {
            ui_label(a, F("Share price %u %s", co->share_price, c->countries[co->country].code));
            if (act(a, "Buy shares", CIV_OP_BUY_SHARES, u->company, 0, q)) return;
            uint32_t held = 0;
            for (int h = 0; h < CIV_HOLDINGS; h++) if (p->holding_company[h] == u->company) held = p->holding_shares[h];
            if (held && act(a, "Sell shares", CIV_OP_SELL_SHARES, u->company, 0, OG_MIN(q, held))) return;
        }
        if (act(a, "Buy a local index fund", CIV_OP_INDEX_FUND, 0, 0, q)) return;
        ui_label_color(a, "Your portfolio", 0xffffff);
        for (int h = 0; h < CIV_HOLDINGS; h++) {
            if (p->holding_company[h] >= CIV_COMPANIES) continue;
            CivCompany *k = &c->companies[p->holding_company[h]];
            if (ui_button(a, F("%s: %u shares", k->name, p->holding_shares[h]))) { u->company = p->holding_company[h]; return; }
        }
        break;
    }

    case P_COUNTRIES: {
        u->country = OG_CLAMP(u->country, 0, OG_COUNTRIES - 1);
        pick(a, "Country", &u->country, OG_COUNTRIES, c->countries[u->country].name);
        country_summary(a, c, u->country);
        if (u->country != here) {
            if (ui_button(a, F("Fly there for %u %s", (unsigned)cost_of(c, here, 50), n->code))) {
                if (civ_send(a, CIV_OP_TRAVEL, u->country, 0, 0)) {
                    u->travel_to = u->country + 1;
                    u->travel_since = a->now;
                    u->travel_from = a->body.position;
                    app_screen(a, SCR_PLAY);
                }
                return;
            }
            if (ui_button(a, "Set a waypoint to drive there")) {
                double x, z;
                og_country_center(u->country, &x, &z);
                waypoint(a, x, z, c->countries[u->country].capital);
                return;
            }
        }
        if (u->country == here) {
            if (act(a, "Stay at a hotel", CIV_OP_HOTEL, 0, 0, 0)) return;
            if (a->city.waypoint && ui_button(a, "Take a taxi to your waypoint")) {
                OgAction t;
                memset(&t, 0, sizeof(t));
                t.type = OG_ACT_CIV; t.material = CIV_OP_TAXI;
                t.x = (int32_t)floor(a->city.waypoint_pos.x); t.z = (int32_t)floor(a->city.waypoint_pos.z);
                og_session_move(a->session, a->body.position, a->yaw, a->pitch);
                if (og_session_action(a->session, &t)) {
                    u->travel_to = here + 1; u->travel_since = a->now; u->travel_from = a->body.position;
                    app_screen(a, SCR_PLAY);
                } else app_notice(a, "%.180s", og_session_status(a->session));
                return;
            }
            for (int k = 0; k < OG_SITE_COUNT; k++)
                if (ui_button(a, F("Take a bus to the %s", og_site_name(k)))) {
                    if (civ_send(a, CIV_OP_SITE_TRIP, k, 0, 0)) {
                        u->travel_to = here + 1; u->travel_since = a->now; u->travel_from = a->body.position;
                        app_screen(a, SCR_PLAY);
                    }
                    return;
                }
        }
        for (int k = 0; k < OG_SITE_COUNT; k++) {
            if (ui_button(a, F("Navigate to %s", og_site_name(k)))) {
                OgSite s;
                og_site(u->country, k, &s);
                waypoint(a, s.x + s.half + 4, s.z, og_site_name(k));
                return;
            }
        }
        break;
    }

    case P_GOVERNMENT: {
        country_summary(a, c, p->citizenship);
        ui_label(a, F("Next election in %u days", home->election_in));
        if (here != p->citizenship && act(a, F("Become a citizen of %s", n->name), CIV_OP_CITIZENSHIP, 0, 0, 0)) return;
        if (home->ruler != me) {
            if (act(a, "Run for office", CIV_OP_CAMPAIGN, 0, 0, 0)) return;
            if (act(a, "Start a rebellion", CIV_OP_REBEL, 0, 0, 0)) return;
            for (int b = 0; b < 5; b++) {
                bool on = (home->laws >> b) & 1;
                if (home->ruler == CIV_NONE) {
                    if (act(a, F("Lobby to %s %s", on ? "repeal" : "enact", og_civ_law(b)), CIV_OP_LOBBY, b, 0, 0)) return;
                } else ui_label(a, F("%s: %s", og_civ_law(b), on ? "in effect" : "off"));
            }
            if (act(a, "Join a protest", CIV_OP_PROTEST, 0, 0, 0)) return;
            break;
        }
        int d = ui_choice(a, "Income tax", F("%u%%", home->tax));
        if (d) { civ_send(a, CIV_OP_TAX, 0, 0, (uint32_t)OG_CLAMP(home->tax + d * 2, 0, 60)); return; }
        d = ui_choice(a, "Tariff", F("%u%%", home->tariff));
        if (d) { civ_send(a, CIV_OP_TARIFF, 0, 0, (uint32_t)OG_CLAMP(home->tariff + d * 2, 0, 50)); return; }
        d = ui_choice(a, "Interest rate", F("%u%%", home->interest));
        if (d) { civ_send(a, CIV_OP_INTEREST, 0, 0, (uint32_t)OG_CLAMP(home->interest + d, 0, 20)); return; }
        for (int b = 0; b < 5; b++)
            if (act(a, F("%s %s", (home->laws >> b) & 1 ? "Repeal" : "Enact", og_civ_law(b)), CIV_OP_LAW, b, 0, 0)) return;
        static const char *const programs[] = {"schools", "hospitals", "infrastructure", "culture", "research", "police"};
        for (int i = 0; i < 6; i++)
            if (act(a, F("Fund %s", programs[i]), CIV_OP_FUND, i, 0, 0)) return;
        if (act(a, "Print money", CIV_OP_PRINT_MONEY, 0, 0, 0)) return;
        if (act(a, "Resign", CIV_OP_RESIGN, 0, 0, 0)) return;
        break;
    }

    case P_WAR: {
        ui_label(a, F("%s army: %u soldiers", home->name, (unsigned)home->army));
        if (p->job != CIV_JOB_SOLDIER) {
            if (act(a, "Enlist in the army", CIV_OP_ENLIST, 0, 0, 0)) return;
        } else {
            if (act(a, "Fight on the front line", CIV_OP_FIGHT, 0, 0, 0)) return;
            if (ui_button(a, "Lead a skirmish in person")) { battle_start(a); return; }
        }
        u->country = OG_CLAMP(u->country, 0, OG_COUNTRIES - 1);
        if (u->country == p->citizenship) u->country = (u->country + 1) % OG_COUNTRIES;
        pick(a, "Country", &u->country, OG_COUNTRIES, c->countries[u->country].name);
        CivCountry *o = &c->countries[u->country];
        ui_label(a, F("%s, relations %d, army %u", og_civ_relation(home->relation[u->country]),
                      home->opinion[u->country], (unsigned)o->army));
        if (home->ruler == me) {
            if (act(a, "Recruit 500 soldiers", CIV_OP_RECRUIT, 0, 0, 0)) return;
            if (act(a, "Send aid", CIV_OP_DIPLOMACY, u->country, 4, 0)) return;
            if (act(a, "Sign a trade pact", CIV_OP_DIPLOMACY, u->country, CIV_REL_TRADE, 0)) return;
            if (act(a, "Form an alliance", CIV_OP_DIPLOMACY, u->country, CIV_REL_ALLIANCE, 0)) return;
            if (act(a, "Declare war", CIV_OP_DIPLOMACY, u->country, CIV_REL_WAR, 0)) return;
            if (act(a, "Make peace or end agreement", CIV_OP_DIPLOMACY, u->country, CIV_REL_NEUTRAL, 0)) return;
            if (act(a, "Send a diplomatic mission", CIV_OP_EMBASSY, u->country, 0, 0)) return;
            if (act(a, "Return captured territory", CIV_OP_LIBERATE, u->country, 0, 0)) return;
            if (o->controller == p->citizenship && act(a, "Collect tribute", CIV_OP_VASSAL, u->country, 0, 0)) return;
            if (act(a, "Disband 500 soldiers", CIV_OP_DISBAND, 0, 0, 0)) return;
            if (act(a, "Issue war bonds", CIV_OP_WAR_BONDS, 0, 0, 0)) return;
        }
        for (int i = 0; i < OG_COUNTRIES; i++)
            for (int j = i + 1; j < OG_COUNTRIES; j++)
                if (c->countries[i].relation[j] == CIV_REL_WAR)
                    ui_label_color(a, F("War: %s against %s (%u days)", c->countries[i].name, c->countries[j].name,
                                        c->countries[i].war_days[j]), 0xff8080);
        break;
    }

    case P_SPORTS: {
        ui_label(a, F("Season %u", c->season));
        if (c->champion < CIV_TEAMS) ui_label(a, F("Reigning champions: %s", c->teams[c->champion].name));
        u->team = OG_CLAMP(u->team, 0, CIV_TEAMS - 1);
        pick(a, "Team", &u->team, CIV_TEAMS, c->teams[u->team].name);
        CivTeam *t = &c->teams[u->team];
        ui_label(a, F("Rating %u, %u wins, %u draws, %u losses, %u titles", t->rating, t->wins, t->draws, t->losses, t->titles));
        if (t->last_opponent < CIV_TEAMS)
            ui_label(a, F("Last match: %u-%u against %s", t->last_for, t->last_against, c->teams[t->last_opponent].name));
        if (act(a, p->job == CIV_JOB_ATHLETE ? "Play a match" : "Train", CIV_OP_MATCH, 0, 0, 0)) return;
        OgSite stadium;
        if (og_site_near(a->body.position.x, a->body.position.z, 12, &stadium) && stadium.kind == OG_SITE_STADIUM) {
            if (ui_button(a, "Kick a ball on the pitch")) { soccer_start(a); return; }
        } else if (ui_button(a, "Navigate to the stadium")) {
            og_site(here, OG_SITE_STADIUM, &stadium);
            waypoint(a, stadium.x, stadium.z, og_site_name(OG_SITE_STADIUM));
            return;
        }
        if (act(a, "Enter a tournament", CIV_OP_TOURNAMENT, 0, 0, 0)) return;
        if (act(a, "Coach the local team", CIV_OP_COACH, 0, 0, 0)) return;
        if (act(a, "Try out for this team", CIV_OP_TRYOUT, u->team, 0, 0)) return;
        if (t->owner == CIV_NONE && act(a, F("Buy this team for %u %s", (unsigned)cost_of(c, t->country, 20000),
                                             c->countries[t->country].code), CIV_OP_BUY_TEAM, u->team, 0, 0)) return;
        if (t->owner == me && act(a, "Invest in training", CIV_OP_TRAIN_TEAM, u->team, 0, 0)) return;
        if (t->owner == me && act(a, "Sell this team", CIV_OP_SELL_TEAM, u->team, 0, 0)) return;
        for (int i = 0; i < CIV_COMPANIES; i++)
            if (c->companies[i].active && c->companies[i].owner == me) {
                if (act(a, F("Have %s sponsor this team", c->companies[i].name), CIV_OP_SPONSOR, i, u->team, 0)) return;
                break;
            }
        uint32_t q = quantity(a);
        if (act(a, "Bet on this team", CIV_OP_BET, u->team, 0, q)) return;
        break;
    }

    case P_SOCIETY: {
        char phrase[64];
        og_civ_phrase(w, here, 0, phrase, sizeof(phrase));
        ui_label(a, F("%s culture: %s", n->name, n->culture));
        ui_label(a, F("Greeting in %s: %s", n->language, phrase));
        u->country = OG_CLAMP(u->country, 0, OG_COUNTRIES - 1);
        pick(a, "Language", &u->country, OG_COUNTRIES, c->countries[u->country].language);
        ui_label(a, F("Fluency %u%%", p->languages[u->country]));
        if (act(a, "Take a language lesson", CIV_OP_LEARN, u->country, 0, 0)) return;
        static const char *const words[] = {"hello", "thanks", "food", "money", "friend", "city"};
        for (int i = 0; i < 6; i++) {
            char word[16];
            og_civ_word(w->seed, u->country, 2000 + i, word, sizeof(word));
            ui_label(a, F("%s: %s", words[i], word));
        }
        if (act(a, "Meet new people", CIV_OP_SOCIALIZE, 0, 0, 0)) return;
        if (act(a, p->art >= 5 ? "Perform a concert" : "Attend a concert", CIV_OP_CONCERT, 0, 0, 0)) return;
        if (act(a, "Visit a museum", CIV_OP_MUSEUM, 0, 0, 0)) return;
        if (act(a, "Exhibit your collection", CIV_OP_EXHIBIT, 0, 0, 0)) return;
        if (n->festival && act(a, "Join the festival", CIV_OP_FESTIVAL, 0, 0, 0)) return;
        uint32_t q = quantity(a);
        if (act(a, "Donate to the community", CIV_OP_DONATE, 0, 0, q)) return;
        break;
    }

    case P_PROPERTY:
        if (p->home < OG_COUNTRIES) ui_label(a, F("Home in %s, level %u", c->countries[p->home].capital, p->home_level));
        if (act(a, F("%s for %u %s", p->home < OG_COUNTRIES ? "Upgrade home" : "Buy a home",
                     (unsigned)cost_of(c, here, 1500u * (p->home_level + 1u)), n->code), CIV_OP_BUY_HOME, 0, 0, 0)) return;
        if (p->home < OG_COUNTRIES && act(a, "Sell home", CIV_OP_SELL_HOME, 0, 0, 0)) return;
        ui_label(a, F("Car: %s", og_civ_car(p->car_model)));
        if (p->car_model && act(a, "Sell car", CIV_OP_SELL_CAR, 0, 0, 0)) return;
        for (int i = p->car_model + 1; i <= 4; i++)
            if (act(a, F("Buy %s for %u %s", og_civ_car(i), (unsigned)cost_of(c, here, 1000u << (i - 1)), n->code),
                    CIV_OP_BUY_CAR, i, 0, 0)) return;
        break;

    case P_CRAFT:
        ui_label(a, "Gather food at a farm and ore or fuel at a mine. Manufacture goods at a factory.");
        if (act(a, "Gather resources here", CIV_OP_GATHER, 0, 0, 0)) return;
        if (act(a, "Forage for food", CIV_OP_FORAGE, 0, 0, 0)) return;
        if (act(a, "Fish", CIV_OP_FISH, 0, 0, 0)) return;
        if (p->goods[CIV_VEHICLES] && act(a, "Recycle a vehicle", CIV_OP_RECYCLE, 0, 0, 0)) return;
        static const char *const recipes[] = {
            "2 Ore + 1 Fuel", "2 Food", "2 Steel + 1 Fuel", "2 Steel + 1 Electronics",
            "2 Food + 1 Fuel", "2 Steel + 1 Electronics"
        };
        for (int i = CIV_IND_STEELWORKS; i <= CIV_IND_DEFENSE; i++)
            if (act(a, F("%s from %s", og_civ_good(og_civ_industry_output(i)), recipes[i - CIV_IND_STEELWORKS]),
                    CIV_OP_CRAFT, i, 0, 0)) return;
        for (int g = 0; g < CIV_GOODS; g++)
            if (p->goods[g]) ui_label(a, F("%s: %u", og_civ_good(g), p->goods[g]));
        for (int k = 0; k < 3; k++)
            if (ui_button(a, F("Navigate to %s", og_site_name(k)))) {
                OgSite s;
                og_site(here, k, &s);
                waypoint(a, s.x + s.half + 4, s.z, og_site_name(k));
                return;
            }
        break;

    case P_TRADE: {
        uint32_t q = quantity(a);
        pick(a, "Goods", &u->good, CIV_GOODS, og_civ_good(u->good));
        uint32_t price = og_civ_price(c, here, u->good);
        if (act(a, F("Offer for sale at %u %s each", (unsigned)price, n->code), CIV_OP_ORDER, u->good, (int)price,
                OG_MIN(q, (uint32_t)p->goods[u->good]))) return;
        for (int i = 0; i < CIV_ORDERS; i++) {
            CivOrder *o = &c->orders[i];
            if (!o->active) continue;
            const char *label = F("%s %u %s at %u %s from %.16s", o->seller == me ? "Cancel" : "Buy", o->quantity,
                                  og_civ_good(o->good), o->price, c->countries[o->country].code, w->members[o->seller].name);
            if (act(a, label, o->seller == me ? CIV_OP_CANCEL_ORDER : CIV_OP_FILL, i, 0, 0)) return;
        }
        if (w->member_count > 1) {
            u->player = OG_CLAMP(u->player, 0, w->member_count - 1);
            if (u->player == me) u->player = (me + 1) % w->member_count;
            pick(a, "Pay player", &u->player, w->member_count, w->members[u->player].name);
            if (ui_button(a, "Send payment")) { send_full(a, CIV_OP_PAY_PLAYER, 0, 0, q, NULL, u->player); return; }
        }
        break;
    }

    case P_CAREER:
        ui_label(a, F("Current job: %s. Education %u", og_civ_job(p->job), p->education));
        if (p->job >= CIV_JOB_POLICE && act(a, "Perform your duties", CIV_OP_DUTY, 0, 0, 0)) return;
        for (int j = CIV_JOB_POLICE; j < CIV_JOB_COUNT; j++) {
            static const uint8_t need[] = {10, 50, 30, 50, 0, 20, 40};
            if (j != p->job && act(a, F("Become a %s (education %u)", og_civ_job(j), need[j - CIV_JOB_POLICE]),
                                   CIV_OP_CAREER, j, 0, 0)) return;
        }
        if (act(a, "Create art", CIV_OP_CREATE_ART, 0, 0, 0)) return;
        if (act(a, "Work on an invention", CIV_OP_INVENT, 0, 0, 0)) return;
        ui_label(a, F("Artworks %u, inventions %u, fame %u", p->art, p->inventions, p->fame));
        break;

    case P_FAMILY:
        ui_label(a, F("Age %u, happiness %u", p->age, p->happiness));
        if (p->partner < OG_COUNTRIES) ui_label(a, F("%s from %s", p->married ? "Spouse" : "Partner", c->countries[p->partner].capital));
        else ui_label(a, "You are single. Meet new people to find a partner.");
        ui_label(a, F("Children: %u", p->children));
        if (act(a, "Meet new people", CIV_OP_SOCIALIZE, 0, 0, 0)) return;
        if (!p->married && act(a, "Get married", CIV_OP_MARRY, 0, 0, 0)) return;
        if (p->married && act(a, "Have a child", CIV_OP_CHILD, 0, 0, 0)) return;
        if ((p->married || p->children) && act(a, "Spend time with family", CIV_OP_FAMILY_TIME, 0, 0, 0)) return;
        if (p->children && act(a, "Pay for your children's schooling", CIV_OP_TEACH_CHILD, 0, 0, 0)) return;
        if (p->age >= 50 && act(a, "Retire", CIV_OP_RETIRE, 0, 0, 0)) return;
        if (p->age >= 60 && p->children && act(a, "Pass the family estate to your heir", CIV_OP_INHERIT, 0, 0, 0)) return;
        if (p->married && act(a, "Divorce", CIV_OP_DIVORCE, 0, 0, 0)) return;
        break;

    case P_LIFESTYLE:
        ui_label(a, F("Fitness %u, happiness %u, outfit %s, pet %s", p->fitness, p->happiness,
                      og_civ_outfit(p->outfit), og_civ_pet(p->pet)));
        ui_label(a, F("Stress %u, title %s", p->stress, og_civ_title(p->title)));
        if (c->holiday && act(a, F("Celebrate %s", og_civ_holiday(c->holiday)), CIV_OP_HOLIDAY, 0, 0, 0)) return;
        if (act(a, "See a therapist", CIV_OP_THERAPY, 0, 0, 0)) return;
        if (p->home < OG_COUNTRIES && act(a, F("Decorate your home (level %u)", p->home_style), CIV_OP_DECORATE, 0, 0, 0)) return;
        if (act(a, F("Give 500 %s to charity", n->code), CIV_OP_CHARITY, 0, 0, 500)) return;
        if (act(a, "Apply for an honorary title", CIV_OP_TITLE, 0, 0, 0)) return;
        if (here != p->citizenship && p->citizenship2 != here + 1 &&
            act(a, F("Apply for dual citizenship in %s", n->name), CIV_OP_DUAL_CITIZEN, 0, 0, 0)) return;
        if (act(a, "Exercise", CIV_OP_EXERCISE, 0, 0, 0)) return;
        if (act(a, "Relax at a spa", CIV_OP_RELAX, 0, 0, 0)) return;
        if (act(a, "Go sightseeing", CIV_OP_TOUR, 0, 0, 0)) return;
        if (act(a, "Volunteer", CIV_OP_VOLUNTEER, 0, 0, 0)) return;
        if (act(a, F("Visit a place of worship (%s)", og_civ_religion(n->religion)), CIV_OP_WORSHIP, 0, 0, 0)) return;
        if (act(a, p->insurance ? "Cancel health insurance" : "Buy health insurance", CIV_OP_INSURE, 0, 0, 0)) return;
        if (!p->license && act(a, "Get a driving license", CIV_OP_LICENSE, 0, 0, 0)) return;
        if (!p->pet) for (int i = 1; i <= 3; i++) if (act(a, F("Adopt a %s", og_civ_pet(i)), CIV_OP_PET, i, 0, 0)) return;
        for (int i = 0; i <= 4; i++)
            if (i != p->outfit && act(a, F("Buy %s", og_civ_outfit(i)), CIV_OP_OUTFIT, i, 0, 0)) return;
        break;

    case P_GUILD: {
        if (p->guild < CIV_GUILDS) {
            CivGuild *g = &c->guilds[p->guild];
            ui_label_color(a, F("%s (%s), level %u", g->name, og_civ_guild_kind(g->kind), g->level), 0xffffff);
            ui_label(a, F("Funds %u %s, led by %.20s", (unsigned)g->funds, c->countries[g->country].code, w->members[g->leader].name));
            for (int i = 0; i < w->member_count; i++) if (c->players[i].guild == p->guild) ui_label(a, w->members[i].name);
            uint32_t q = quantity(a);
            if (act(a, "Contribute funds", CIV_OP_GUILD_FUND, 0, 0, q)) return;
            ui_label(a, F("Prestige %u", g->prestige));
            if (act(a, "Work on an organization project", CIV_OP_GUILD_PROJECT, 0, 0, 0)) return;
            if (g->leader == me) {
                if (act(a, "Upgrade organization", CIV_OP_GUILD_UPGRADE, 0, 0, 0)) return;
                if (act(a, "Share half the funds with members", CIV_OP_GUILD_PAYOUT, 0, 0, 0)) return;
                for (int i = 0; i < w->member_count; i++)
                    if (i != me && c->players[i].guild == p->guild && ui_button(a, F("Remove %.20s", w->members[i].name))) {
                        send_full(a, CIV_OP_GUILD_KICK, 0, 0, 0, NULL, i); return;
                    }
            }
            if (act(a, "Leave organization", CIV_OP_GUILD_LEAVE, 0, 0, 0)) return;
            break;
        }
        for (int i = 0; i < CIV_GUILDS; i++)
            if (c->guilds[i].active && act(a, F("Join %s", c->guilds[i].name), CIV_OP_GUILD_JOIN, i, 0, 0)) return;
        u->choice = OG_CLAMP(u->choice, 0, 5);
        pick(a, "Type", &u->choice, 6, og_civ_guild_kind(u->choice));
        ui_field(a, "Organization name", u->name, sizeof(u->name), false);
        if (ui_button(a, F("Found for %u %s", (unsigned)cost_of(c, here, 1000), n->code))) {
            send_full(a, CIV_OP_GUILD_CREATE, u->choice, 0, 0, u->name, -1);
            return;
        }
        break;
    }

    case P_REALTY:
        ui_label(a, "Rental properties pay you every day.");
        for (int i = 0; i < CIV_PROPERTIES; i++)
            if (p->property_country[i] && act(a, F("Sell %s in %s", og_civ_property(p->property_kind[i]),
                                                   c->countries[p->property_country[i] - 1].capital), CIV_OP_PROPERTY_SELL, i, 0, 0)) return;
        for (int i = 0; i < 6; i++)
            if (act(a, F("Buy %s for %u %s", og_civ_property(i), (unsigned)cost_of(c, here, og_civ_property_cost(i)), n->code),
                    CIV_OP_PROPERTY_BUY, i, 0, 0)) return;
        if (p->home < OG_COUNTRIES && ui_button(a, "Go home")) {
            if (civ_send(a, CIV_OP_GO_HOME, 0, 0, 0)) {
                u->travel_to = p->home + 1;
                u->travel_since = a->now;
                u->travel_from = a->body.position;
                app_screen(a, SCR_PLAY);
            }
            return;
        }
        break;

    case P_FINANCE: {
        ui_label(a, F("Global economy: %s (%u)", c->cycle > 70 ? "boom" : c->cycle < 30 ? "recession" : "steady", c->cycle));
        uint32_t q = quantity(a);
        u->country = OG_CLAMP(u->country, 0, OG_COUNTRIES - 1);
        pick(a, "Bond issuer", &u->country, OG_COUNTRIES, c->countries[u->country].name);
        if (act(a, F("Buy a 20-day bond in %s", c->countries[u->country].code), CIV_OP_BOND, u->country, 0, q)) return;
        for (int i = 0; i < CIV_BONDS; i++)
            if (p->bond_country[i]) ui_label(a, F("%u %s bond, %u days left", (unsigned)p->bond_value[i],
                                                  c->countries[p->bond_country[i] - 1].code, p->bond_days[i]));
        CivCompany *co = company_picker(a, c, -1, -1, false);
        if (co && co->owner == CIV_NONE) {
            uint64_t price = (uint64_t)co->cash + (uint64_t)co->share_price * co->shares / 2;
            if (act(a, F("Acquire for %llu %s", (unsigned long long)price, c->countries[co->country].code),
                    CIV_OP_ACQUIRE, u->company, 0, 0)) return;
        }
        if (co && co->owner == me) {
            ui_label(a, F("Research %u, brand %u%s", co->research, co->brand, co->strike ? ", on strike" : ""));
            if (act(a, "Fund research", CIV_OP_RESEARCH, u->company, 0, 0)) return;
            if (act(a, "Run an advertising campaign", CIV_OP_ADVERTISE, u->company, 0, 0)) return;
            if (act(a, F("Export to %s", c->countries[u->country].name), CIV_OP_EXPORT, u->company, u->country + 1, 0)) return;
            if (co->export_to && act(a, "Stop exporting", CIV_OP_EXPORT, u->company, 0, 0)) return;
            if (co->country != here && act(a, "Relocate company here", CIV_OP_RELOCATE, u->company, 0, 0)) return;
        }
        break;
    }

    case P_LEISURE: {
        if (c->olympics) {
            ui_label_color(a, "The World Games are underway!", 0xffd96b);
            if (act(a, "Compete in the World Games", CIV_OP_OLYMPICS, 0, 0, 0)) return;
        } else ui_label(a, F("Next World Games in %u days", (unsigned)(120 - c->day % 120)));
        for (int i = 0; i < OG_COUNTRIES; i++)
            if (c->medals[i]) ui_label(a, F("%s: %u medals", c->countries[i].name, c->medals[i]));
        if (act(a, "Enter a street race", CIV_OP_RACE, 0, 0, 0)) return;
        ui_label_color(a, "Street activities", 0xffffff);
        if (ui_button(a, "Drive a taxi fare")) { activity_start(a, 0); return; }
        if (ui_button(a, "Race through checkpoints")) { activity_start(a, 1); return; }
        if (ui_button(a, "Patrol the city")) { activity_start(a, 3); return; }
        if (ui_button(a, "Courier rush")) { activity_start(a, 4); return; }
        if (ui_button(a, "Haul freight to another country")) { activity_start(a, 5); return; }
        if (u->activity && ui_button(a, "Stop current activity")) { u->activity = 0; a->city.waypoint = false; return; }
        uint32_t q = quantity(a);
        if (act(a, "Play at the casino", CIV_OP_CASINO, 0, 0, OG_MIN(q, 5000u))) return;
        break;
    }

    case P_CRIME: {
        ui_label(a, F("Wanted level %u. Bounty on you: %u", p->wanted, (unsigned)p->bounty));
        if (act(a, "Commit a robbery", CIV_OP_STEAL, 0, 0, 0)) return;
        if (p->wanted && act(a, "Bribe the police", CIV_OP_BRIBE, 0, 0, 0)) return;
        uint32_t q = quantity(a);
        pick(a, "Goods", &u->good, CIV_GOODS, og_civ_good(u->good));
        if (act(a, "Smuggle goods", CIV_OP_SMUGGLE, u->good, 0, OG_MIN(q, (uint32_t)p->goods[u->good]))) return;
        if (w->member_count > 1) {
            u->player = OG_CLAMP(u->player, 0, w->member_count - 1);
            if (u->player == me) u->player = (me + 1) % w->member_count;
            pick(a, "Target", &u->player, w->member_count, w->members[u->player].name);
            if (ui_button(a, F("Place bounty in %s", c->countries[0].code))) {
                send_full(a, CIV_OP_BOUNTY, 0, 0, OG_MAX(q, 100u), NULL, u->player); return;
            }
            if (ui_button(a, F("Hunt target (bounty %u)", (unsigned)c->players[u->player].bounty))) {
                send_full(a, CIV_OP_HUNT, 0, 0, 0, NULL, u->player); return;
            }
        }
        break;
    }

    case P_STATE: {
        for (int i = 0; i < CIV_WONDERS; i++) {
            if (home->wonders & (1u << i)) ui_label_color(a, F("%s: built", og_civ_wonder(i)), 0x8de3a5);
            else if (home->wonder == i + 1) ui_label(a, F("%s: %u%% built", og_civ_wonder(i), home->wonder_progress * 5u));
            else if (home->ruler == me && act(a, F("Build %s", og_civ_wonder(i)), CIV_OP_WONDER, i, 0, 0)) return;
        }
        if (home->ruler != me) { ui_label(a, "Become head of state to direct national projects."); break; }
        if (act(a, "Clean up pollution and corruption", CIV_OP_CLEANUP, 0, 0, 0)) return;
        if (act(a, "Fortify the nation", CIV_OP_FORTIFY, 0, 0, 0)) return;
        u->country = OG_CLAMP(u->country, 0, OG_COUNTRIES - 1);
        pick(a, "Country", &u->country, OG_COUNTRIES, c->countries[u->country].name);
        if (act(a, (home->sanctions >> u->country) & 1 ? "Lift sanctions" : "Impose sanctions", CIV_OP_SANCTION, u->country, 0, 0)) return;
        if (act(a, "Send spies", CIV_OP_SPY, u->country, 0, 0)) return;
        CivCompany *sc = company_picker(a, c, p->citizenship, -1, false);
        if (sc) {
            if (act(a, "Subsidize this company", CIV_OP_SUBSIDY, u->company, 0, 0)) return;
            if (act(a, "Bail out this company", CIV_OP_BAILOUT, u->company, 0, 0)) return;
            if (sc->owner != CIV_NONE) { if (act(a, "Nationalize this company", CIV_OP_NATIONALIZE, u->company, 0, 0)) return; }
            else if (act(a, "Sell a stake in this company", CIV_OP_PRIVATIZE, u->company, 0, 0)) return;
        }
        u->choice = OG_CLAMP(u->choice, 0, CIV_GOV_COUNT - 1);
        pick(a, "Reform into", &u->choice, CIV_GOV_COUNT, og_civ_government(u->choice));
        if (act(a, "Reform the government", CIV_OP_REFORM, u->choice, 0, 0)) return;
        for (int i = 0; i < w->member_count; i++)
            if ((c->players[i].jail || c->players[i].wanted) && ui_button(a, F("Pardon %.20s", w->members[i].name))) {
                send_full(a, CIV_OP_PARDON, 0, 0, 0, NULL, i); return;
            }
        break;
    }

    case P_GOALS:
        for (int i = 0; i < CIV_MILESTONES; i++) {
            bool done = (p->milestones >> i) & 1;
            ui_label_color(a, F("%s %s", done ? "[x]" : "[ ]", og_civ_milestone(i)), done ? 0x8de3a5 : 0xb9c8d6);
        }
        ui_label_color(a, "Richest players", 0xffffff);
        for (int i = 0; i < w->member_count; i++)
            if (c->players[i].active) ui_label(a, F("%.20s: %u", w->members[i].name, (unsigned)og_civ_net_worth(w, i)));
        break;

    case P_BUILD:
        ui_label(a, F("Timber %u, steel %u. Buildings are placed in front of you in the countryside.",
                      p->goods[CIV_TIMBER], p->goods[CIV_STEEL]));
        if (act(a, "Gather timber", CIV_OP_CHOP, 0, 0, 0)) return;
        for (int i = 0; i < CIV_BUILD_KINDS; i++) {
            int timber, steel;
            og_civ_build_cost(i, &timber, &steel);
            if (act(a, F("Build %s (%d timber, %d steel)", og_civ_build(i), timber, steel), CIV_OP_BUILD, i,
                    (int)floorf(a->yaw / 1.5708f + .5f) & 3, 0)) return;
        }
        for (int i = 0; i < CIV_BUILDS; i++) {
            CivBuild *b = &c->builds[i];
            if (!b->active || b->owner != me) continue;
            ui_label_color(a, F("%s, level %u", og_civ_build(b->kind), b->level), 0xffffff);
            if (ui_button(a, "Navigate there")) { waypoint(a, b->x + og_civ_build_half(b->kind) + 2, b->z, og_civ_build(b->kind)); return; }
            if (act(a, "Upgrade", CIV_OP_BUILD_UPGRADE, i, 0, 0)) return;
            if (act(a, "Demolish", CIV_OP_DEMOLISH, i, 0, 0)) return;
        }
        break;

    case P_POLITICS:
        ui_label(a, F("Ruling party: %s", og_civ_party(home->ruling_party)));
        for (int i = 0; i < 3; i++) ui_label(a, F("%s: %u support", og_civ_party(i + 1), home->parties[i]));
        ui_label(a, F("Your party: %s. Office: %s", og_civ_party(p->party), og_civ_office(p->office)));
        for (int i = 1; i <= 3; i++)
            if (i != p->party && act(a, F("Join the %s", og_civ_party(i)), CIV_OP_JOIN_PARTY, i, 0, 0)) return;
        if (p->party && act(a, "Campaign for your party", CIV_OP_VOTE, 0, 0, 0)) return;
        if (p->office < 4 && act(a, F("Run for %s", og_civ_office(p->office + 1)), CIV_OP_OFFICE, 0, 0, 0)) return;
        break;

    case P_ROUTES: {
        ui_label(a, "Trade routes automatically ship goods from here to another country each day.");
        for (int i = 0; i < CIV_ROUTES; i++) {
            CivRoute *r = &c->routes[i];
            if (!r->active || r->owner != me) continue;
            if (act(a, F("Close %s %s to %s (profit %u)", og_civ_good(r->good), c->countries[r->from].name,
                         c->countries[r->to].name, (unsigned)r->profit), CIV_OP_ROUTE_CLOSE, i, 0, 0)) return;
        }
        u->country = OG_CLAMP(u->country, 0, OG_COUNTRIES - 1);
        pick(a, "Destination", &u->country, OG_COUNTRIES, c->countries[u->country].name);
        pick(a, "Goods", &u->good, CIV_GOODS, og_civ_good(u->good));
        uint32_t q = quantity(a);
        if (act(a, F("Open route for %u %s", (unsigned)cost_of(c, here, 2000), n->code), CIV_OP_ROUTE, u->country, u->good, q)) return;
        break;
    }

    case P_MEDIA:
        for (int i = 0; i < CIV_MEDIA; i++) {
            CivMedia *md = &c->media[i];
            ui_label_color(a, F("%s (%s), audience %u", md->name, c->countries[md->country].name, md->audience), 0xffffff);
            if (md->owner == CIV_NONE) {
                if (act(a, F("Buy for %u %s", (unsigned)cost_of(c, md->country, 15000), c->countries[md->country].code),
                        CIV_OP_MEDIA_BUY, i, 0, 0)) return;
            } else if (md->owner == me) {
                int d = ui_choice(a, "Editorial stance", og_civ_party(md->stance));
                if (d) { civ_send(a, CIV_OP_MEDIA_STANCE, i, (md->stance + d + 4) % 4, 0); return; }
                if (act(a, "Sell this outlet", CIV_OP_SELL_MEDIA, i, 0, 0)) return;
            } else ui_label(a, F("Owned by %.20s", w->members[md->owner].name));
        }
        break;

    case P_WORLD:
        ui_label(a, F("Global warming index %u", c->climate));
        ui_label(a, F("%s: clean energy %u%%, space %u, navy %u, air force %u", home->name, home->energy_mix,
                      home->space, home->navy, home->airforce));
        ui_label(a, F("Stock index %u", home->index));
        for (int i = 0; i < CIV_TREATIES; i++) {
            CivTreaty *t = &c->treaties[i];
            if (!t->active) continue;
            int count = 0;
            for (int k = 0; k < OG_COUNTRIES; k++) count += (t->members >> k) & 1;
            ui_label(a, F("%s led by %s: %d members, %u days left", og_civ_treaty(t->kind),
                          c->countries[t->proposer].name, count, t->days));
            if (home->ruler == me) {
                bool in = (t->members >> p->citizenship) & 1;
                if (act(a, in ? "Leave this treaty" : "Join this treaty", in ? CIV_OP_TREATY_LEAVE : CIV_OP_TREATY_JOIN, i, 0, 0)) return;
            }
        }
        if (home->ruler == me) {
            u->choice = OG_CLAMP(u->choice, 0, 4);
            pick(a, "New treaty", &u->choice, 5, og_civ_treaty(u->choice));
            if (act(a, "Propose treaty", CIV_OP_TREATY, u->choice, 0, 0)) return;
            if (act(a, "Invest in clean energy", CIV_OP_ENERGY, 0, 0, 0)) return;
            if (act(a, "Fund the space program", CIV_OP_SPACE, 0, 0, 0)) return;
            if (act(a, "Expand the navy", CIV_OP_NAVY, 0, 0, 0)) return;
            if (act(a, "Expand the air force", CIV_OP_AIRFORCE, 0, 0, 0)) return;
            for (int i = 0; i < OG_COUNTRIES; i++)
                if (home->relation[i] == CIV_REL_WAR && act(a, F("Airstrike on %s", c->countries[i].name), CIV_OP_AIRSTRIKE, i, 0, 0)) return;
        }
        break;

    case P_PLAYERS: {
        if (w->member_count < 2) { ui_label(a, "Invite friends to play together."); break; }
        if (p->proposal && act(a, F("Accept %.20s's marriage proposal", w->members[p->proposal - 1].name), CIV_OP_ACCEPT, 0, 0, 0)) return;
        u->player = OG_CLAMP(u->player, 0, w->member_count - 1);
        if (u->player == me) u->player = (me + 1) % w->member_count;
        pick(a, "Player", &u->player, w->member_count, w->members[u->player].name);
        CivPlayer *o = &c->players[u->player];
        ui_label(a, F("%s from %s, reputation %u", og_civ_job(o->job), c->countries[o->citizenship].name, o->reputation));
        if (ui_button(a, "Navigate to this player")) { waypoint(a, w->members[u->player].x, w->members[u->player].z, w->members[u->player].name); return; }
        uint32_t q = quantity(a);
        pick(a, "Goods", &u->good, CIV_GOODS, og_civ_good(u->good));
        if (ui_button(a, "Give goods")) {
            send_full(a, CIV_OP_GIFT_GOODS, u->good, 0, OG_MIN(q, (uint32_t)p->goods[u->good]), NULL, u->player); return;
        }
        if (!p->married && ui_button(a, "Propose marriage")) { send_full(a, CIV_OP_PROPOSE, 0, 0, 0, NULL, u->player); return; }
        if (company_picker(a, c, -1, me, false)) {
            if (ui_button(a, "Hire this player")) { send_full(a, CIV_OP_HIRE_PLAYER, u->company, 0, 0, NULL, u->player); return; }
            if (ui_button(a, "Give this company to the player")) { send_full(a, CIV_OP_TRANSFER_COMPANY, u->company, 0, 0, NULL, u->player); return; }
        }
        break;
    }

    case P_AUCTION:
        ui_label(a, F("Auctions use %s. You have %u.", c->countries[0].code, (unsigned)p->wallet[0]));
        for (int i = 0; i < CIV_AUCTIONS; i++) {
            CivAuction *au = &c->auctions[i];
            if (!au->active) continue;
            if (act(a, F("Bid on %s: %u (%u days%s)", og_civ_collectible(au->item), (unsigned)au->bid, au->days,
                         au->bidder == me ? ", you lead" : ""), CIV_OP_BID, i, 0, 0)) return;
        }
        ui_label_color(a, "Your collection", 0xffffff);
        for (int i = 0; i < CIV_COLLECTIBLES; i++)
            if (p->collection[i] && act(a, F("Sell %s x%u (worth %u)", og_civ_collectible(i), p->collection[i],
                                             (unsigned)c->collectible_value[i]), CIV_OP_SELL_COLLECTIBLE, i, 0, 0)) return;
        break;

    case P_GUIDE:
        ui_label(a, "This world has nine countries, each with its own capital, currency, language and government.");
        ui_label(a, "Start by taking a job or a contract. Earn money, then buy a home, found a company or invest in stocks.");
        ui_label(a, "Build your reputation to enter politics and eventually lead a country.");
        ui_label(a, "Travel by plane from Countries and travel, or drive along the avenues that connect the capitals.");
        ui_label(a, "Farms, mines, factories, stadiums and forts lie in the countryside around each capital.");
        ui_label(a, "Each country uses its own currency. Exchange money at the bank before spending abroad.");
        ui_label(a, "One day in the world economy passes every 30 seconds. Remember to eat.");
        ui_label(a, "Shortcuts: B world menu, J jobs, K markets, N news.");
        break;

    case P_STATS: {
        uint64_t pop = 0, army = 0;
        int companies = 0, wars = 0;
        for (int i = 0; i < OG_COUNTRIES; i++) {
            pop += c->countries[i].population;
            army += c->countries[i].army;
            for (int j = i + 1; j < OG_COUNTRIES; j++) wars += c->countries[i].relation[j] == CIV_REL_WAR;
        }
        for (int i = 0; i < CIV_COMPANIES; i++) companies += c->companies[i].active;
        ui_label(a, F("World population %llu, soldiers %llu", (unsigned long long)pop, (unsigned long long)army));
        ui_label(a, F("%d companies, %d active wars", companies, wars));
        ui_label_color(a, "Country rankings by output", 0xffffff);
        int order[OG_COUNTRIES];
        uint64_t value[OG_COUNTRIES];
        for (int i = 0; i < OG_COUNTRIES; i++) { order[i] = i; value[i] = (uint64_t)c->countries[i].gdp * c->countries[i].rate / 1000; }
        for (int i = 0; i < OG_COUNTRIES; i++)
            for (int j = i + 1; j < OG_COUNTRIES; j++)
                if (value[order[j]] > value[order[i]]) { int t = order[i]; order[i] = order[j]; order[j] = t; }
        for (int i = 0; i < OG_COUNTRIES; i++)
            ui_label(a, F("%d. %s: %llu", i + 1, c->countries[order[i]].name, (unsigned long long)value[order[i]]));
        ui_label_color(a, "League table", 0xffffff);
        for (int i = 0; i < CIV_TEAMS; i++) order[i] = i;
        for (int i = 0; i < CIV_TEAMS; i++)
            for (int j = i + 1; j < CIV_TEAMS; j++) {
                CivTeam *x = &c->teams[order[i]], *y = &c->teams[order[j]];
                if (y->wins * 3 + y->draws > x->wins * 3 + x->draws) { int t = order[i]; order[i] = order[j]; order[j] = t; }
            }
        for (int i = 0; i < CIV_TEAMS; i++) {
            CivTeam *t = &c->teams[order[i]];
            ui_label(a, F("%d. %s: %d points", i + 1, t->name, t->wins * 3 + t->draws));
        }
        break;
    }

    case P_NEWS:
        if (c->holiday) ui_label_color(a, F("Today is %s.", og_civ_holiday(c->holiday)), 0xffd96b);
        for (int i = 0; i < OG_COUNTRIES; i++)
            if (c->countries[i].festival) ui_label_color(a, F("Festival in %s", c->countries[i].capital), 0xffd96b);
        for (int i = 0; i < c->news_count; i++) ui_label(a, F("Day %u: %s", (unsigned)c->news[i].day, c->news[i].text));
        break;
    default:
        break;
    }
    if (ui_button(a, "Close")) app_screen(a, SCR_PLAY);
}

static void follow(OgWorld *w, OgVec3 *pos, float *yaw, OgVec3 target, double speed, double keep, double dt) {
    double dx = target.x - pos->x, dz = target.z - pos->z;
    double d = hypot(dx, dz);
    if (d > keep) {
        double step = OG_MIN(d - keep, speed * dt);
        pos->x += dx / d * step;
        pos->z += dz / d * step;
        *yaw = (float)atan2(dx, dz);
    }
    pos->y = og_world_height(w, pos->x, pos->z);
}

static OgVec3 random_corner(App *a, int salt) {
    double cx, cz;
    og_country_center(og_country_at(a->body.position.x, a->body.position.z), &cx, &cz);
    uint64_t h = og_mix64((uint64_t)(a->now * 1000) + (uint64_t)salt * 7919u);
    double x = cx + ((int)(h % 9) - 4) * 80.0, z = cz + ((int)((h >> 8) % 9) - 4) * 80.0;
    if (hypot(x - a->body.position.x, z - a->body.position.z) < 80) x = cx + (x > cx ? -240 : 240);
    return (OgVec3){x, OG_CITY_GROUND, z};
}

static void activity_next(App *a) {
    CivUI *u = &a->civ;
    if (u->activity == 6) {
        int here = og_country_at(a->body.position.x, a->body.position.z);
        int to = (here + 1 + (int)(a->now) % (OG_COUNTRIES - 1)) % OG_COUNTRIES;
        double x, z;
        og_country_center(to, &x, &z);
        u->activity_goal = (OgVec3){x, OG_CITY_GROUND, z};
    } else u->activity_goal = random_corner(a, u->activity_step);
    a->city.waypoint = true;
    a->city.waypoint_pos = u->activity_goal;
    static const char *const names[] = {"Taxi destination", "Race checkpoint", "", "Patrol point", "Rush drop-off", "Freight destination"};
    og_copy(a->city.waypoint_name, sizeof(a->city.waypoint_name), names[u->activity - 1]);
}

static void activity_start(App *a, int kind) {
    CivUI *u = &a->civ;
    static const double limit[] = {150, 180, 0, 240, 200, 600};
    u->activity = kind + 1;
    u->activity_step = 0;
    u->activity_end = a->now + limit[kind];
    activity_next(a);
    app_screen(a, SCR_PLAY);
    app_notice(a, "Follow the marker before time runs out.");
}

static void soccer_start(App *a) {
    OgSite s;
    og_site(og_country_at(a->body.position.x, a->body.position.z), OG_SITE_STADIUM, &s);
    a->civ.soccer = true;
    a->civ.soccer_ball = (OgVec3){s.x, OG_CITY_GROUND, s.z};
    a->civ.soccer_vel = (OgVec3){0, 0, 0};
    app_screen(a, SCR_PLAY);
    app_notice(a, "Run into the ball to kick it into a goal.");
}

static void battle_start(App *a) {
    OgWorld *w = og_session_world(a->session);
    int me = me_index(a);
    OgCiv *c = w->civ;
    CivCountry *home = &c->countries[c->players[me].citizenship];
    bool war = false;
    for (int i = 0; i < OG_COUNTRIES; i++) if (home->relation[i] == CIV_REL_WAR) war = true;
    if (!war) { app_notice(a, "Your country is not at war."); return; }
    if (og_city_contains(a->body.position.x, a->body.position.z)) { app_notice(a, "Go to the countryside to fight."); return; }
    CivUI *u = &a->civ;
    u->battle = true;
    for (int i = 0; i < 6; i++) {
        double ang = a->yaw + (i - 2.5) * .25;
        double x = a->body.position.x + sin(ang) * 30, z = a->body.position.z + cos(ang) * 30;
        u->foes[i] = (OgVec3){x, og_world_height(w, x, z), z};
        u->foe_hp[i] = 3;
    }
    u->battle_hit = u->foe_attack = a->now;
    app_screen(a, SCR_PLAY);
    app_notice(a, "Enemy soldiers ahead! Face them and click to attack.");
}

static void battle_tick(App *a, double dt) {
    CivUI *u = &a->civ;
    if (!u->battle) return;
    OgWorld *w = og_session_world(a->session);
    OgVec3 me = a->body.position;
    int alive = 0;
    for (int i = 0; i < 6; i++) {
        if (u->foe_hp[i] <= 0) continue;
        alive++;
        float yaw = 0;
        follow(w, &u->foes[i], &yaw, me, 2.5, 1.5, dt);
        if (hypot(u->foes[i].x - me.x, u->foes[i].z - me.z) < 2.5 && a->now - u->foe_attack > 2) {
            u->foe_attack = a->now;
            civ_send(a, CIV_OP_HURT, 0, 0, 5);
        }
    }
    if (a->screen == SCR_PLAY && a->ui.in.mouse_down[0] && a->now - u->battle_hit > .4) {
        u->battle_hit = a->now;
        for (int i = 0; i < 6; i++) {
            if (u->foe_hp[i] <= 0) continue;
            double dx = u->foes[i].x - me.x, dz = u->foes[i].z - me.z, d = hypot(dx, dz);
            float diff = fabsf(remainderf((float)atan2(dx, dz) - a->yaw, 6.2831853f));
            if (d < 40 && diff < .15f) {
                u->foe_hp[i]--;
                cl_audio_play(&a->audio, CL_SND_PLACE, .5f, 0);
                break;
            }
        }
    }
    CivPlayer *p = &w->civ->players[me_index(a)];
    if (!alive) {
        u->battle = false;
        civ_send(a, CIV_OP_FIGHT, 0, 0, 0);
        app_notice(a, "You won the skirmish!");
    } else if (p->health < 15 || a->city.driving) {
        u->battle = false;
        app_notice(a, "You retreated from the skirmish.");
    }
}

static void activities_tick(App *a, double dt) {
    CivUI *u = &a->civ;
    OgVec3 me = a->body.position;
    if (u->activity) {
        int kind = u->activity - 1;
        static const int steps[] = {1, 5, 0, 4, 3, 1};
        if (a->now > u->activity_end) {
            u->activity = 0;
            a->city.waypoint = false;
            app_notice(a, "Time ran out.");
        } else if (hypot(me.x - u->activity_goal.x, me.z - u->activity_goal.z) < 10) {
            if ((kind == 0 || kind == 1 || kind == 5) && !a->city.driving) {
                app_notice(a, "You need to be driving for this.");
            } else if (++u->activity_step >= steps[kind]) {
                u->activity = 0;
                a->city.waypoint = false;
                if (civ_send(a, CIV_OP_ACTIVITY, kind, 0, 0)) app_notice(a, "Activity complete. You were paid.");
                cl_audio_play(&a->audio, CL_SND_COLLECT, .6f, 0);
            } else {
                activity_next(a);
                cl_audio_play(&a->audio, CL_SND_CLICK, .5f, 0);
            }
        }
    }
    if (u->soccer) {
        OgSite s;
        og_site(og_country_at(u->soccer_ball.x, u->soccer_ball.z), OG_SITE_STADIUM, &s);
        if (hypot(me.x - s.x, me.z - s.z) > 80) { u->soccer = false; return; }
        double dx = u->soccer_ball.x - me.x, dz = u->soccer_ball.z - me.z, d = hypot(dx, dz);
        if (d < .9 && d > .01) {
            double kick = 6 + hypot(a->body.velocity.x, a->body.velocity.z) * 2.2;
            u->soccer_vel = (OgVec3){dx / d * kick, 2.5, dz / d * kick};
            cl_audio_play(&a->audio, CL_SND_STEP, .6f, 0);
        }
        u->soccer_vel.y -= 9.8 * dt;
        u->soccer_ball.x += u->soccer_vel.x * dt;
        u->soccer_ball.y += u->soccer_vel.y * dt;
        u->soccer_ball.z += u->soccer_vel.z * dt;
        if (u->soccer_ball.y < OG_CITY_GROUND) { u->soccer_ball.y = OG_CITY_GROUND; u->soccer_vel.y *= -.4; }
        double drag = OG_MAX(0, 1 - 1.2 * dt);
        u->soccer_vel.x *= drag;
        u->soccer_vel.z *= drag;
        double lx = u->soccer_ball.x - s.x, lz = u->soccer_ball.z - s.z;
        if (fabs(lx) > 32 && fabs(lz) < 3.5 && u->soccer_ball.y < OG_CITY_GROUND + 2.4) {
            if (civ_send(a, CIV_OP_ACTIVITY, 2, 0, 0)) app_notice(a, "Goal!");
            cl_audio_play(&a->audio, CL_SND_COLLECT, .7f, 0);
            u->soccer_ball = (OgVec3){s.x, OG_CITY_GROUND, s.z};
            u->soccer_vel = (OgVec3){0, 0, 0};
        } else {
            if (fabs(lx) > 35) u->soccer_vel.x = -u->soccer_vel.x;
            if (fabs(lz) > 25) u->soccer_vel.z = -u->soccer_vel.z;
            u->soccer_ball.x = s.x + OG_CLAMP(lx, -35, 35);
            u->soccer_ball.z = s.z + OG_CLAMP(lz, -25, 25);
        }
    }
}

void civ_tick(App *a, double dt) {
    OgWorld *w = a->session ? og_session_world(a->session) : NULL;
    OgMember *m = city_member(a);
    if (!w || !m || !w->civ || !w->civ->rng || !a->player_ready) return;
    CivUI *u = &a->civ;
    if (u->travel_to) {
        if (og_country_at(m->x, m->z) == u->travel_to - 1 &&
            (og_country_at(u->travel_from.x, u->travel_from.z) != u->travel_to - 1 ||
             hypot(m->x - u->travel_from.x, m->z - u->travel_from.z) > 1.0 || a->now - u->travel_since > 1)) {
            OgVec3 p = {m->x, m->y, m->z};
            og_body_init(&a->body, p);
            a->body.grounded = true;
            a->previous_position = p;
            if (u->activity) { u->activity = 0; a->city.waypoint = false; }
            u->battle = u->soccer = u->police_active = u->pet_placed = false;
            memset(a->city.pedestrians, 0, sizeof(a->city.pedestrians));
            memset(a->city.traffic, 0, sizeof(a->city.traffic));
            app_notice(a, "Welcome to %s, %s.", w->civ->countries[u->travel_to - 1].capital,
                       w->civ->countries[u->travel_to - 1].name);
            u->travel_to = 0;
        } else if (a->now - u->travel_since > 5) u->travel_to = 0;
    }
    OgCiv *c = w->civ;
    if (c->news_count && strcmp(u->seen_news, c->news[0].text)) {
        if (u->seen_news[0]) app_notice(a, "News: %s", c->news[0].text);
        og_copy(u->seen_news, sizeof(u->seen_news), c->news[0].text);
    }
    uint32_t country_now = (uint32_t)og_country_at(a->body.position.x, a->body.position.z) + 1;
    if (u->seen_country && u->seen_country != country_now && !u->travel_to)
        app_notice(a, "Entering %s.", c->countries[country_now - 1].name);
    u->seen_country = country_now;
    activities_tick(a, dt);
    battle_tick(a, dt);
    CivPlayer *p = &c->players[m - w->members];
    OgVec3 me = a->body.position;
    if (p->pet) {
        double d = hypot(u->pet_pos.x - me.x, u->pet_pos.z - me.z);
        if (!u->pet_placed || d > 40) { u->pet_pos = (OgVec3){me.x + 1, me.y, me.z + 1}; u->pet_placed = true; }
        follow(w, &u->pet_pos, &u->pet_yaw, me, d > 5 ? 8 : 4, 1.6, dt);
    } else u->pet_placed = false;

    /* Police pursue wanted players through the city. */
    if (p->wanted >= 2 && !p->jail && og_city_contains(me.x, me.z)) {
        if (!u->police_active) {
            double rx = floor(me.x / 80 + .5) * 80;
            u->police_pos = (OgVec3){rx, OG_CITY_GROUND, me.z + 70};
            u->police_active = true;
            u->police_time = 0;
            app_notice(a, "The police are after you!");
        }
        follow(w, &u->police_pos, &u->police_yaw, me, 6 + p->wanted * 2.5, 3, dt);
        if (hypot(u->police_pos.x - me.x, u->police_pos.z - me.z) < 5) {
            u->police_time += dt;
            if (u->police_time > 3) {
                u->police_active = false;
                civ_send(a, CIV_OP_ARREST, 0, 0, 0);
                app_notice(a, "You were arrested by the police.");
            }
        } else u->police_time = 0;
        if (hypot(u->police_pos.x - me.x, u->police_pos.z - me.z) > 160) {
            u->police_active = false;
            civ_send(a, CIV_OP_ESCAPE, 0, 0, 0);
            app_notice(a, "You escaped the police.");
        }
    } else u->police_active = false;
}

void civ_hud(App *a) {
    OgWorld *w = a->session ? og_session_world(a->session) : NULL;
    int me = me_index(a);
    if (!w || me < 0 || !w->civ || !w->civ->rng) return;
    OgCiv *c = w->civ;
    CivPlayer *p = &c->players[me];
    AppUI *ui = &a->ui;
    int vw = (int)((float)a->renderer.width / ui->scale);
    int here = og_country_at(a->body.position.x, a->body.position.z);
    CivCountry *n = &c->countries[here];
    int vh = (int)((float)a->renderer.height / ui->scale);
    if (n->weather == 2 || n->weather == 3 || n->weather == 5) {
        bool snow = n->weather == 5;
        ui_rect(ui, 0, 0, vw, vh, snow ? 0xc8d4e0 : 0x1a2430, n->weather == 3 ? 60 : 30);
        int drops = n->weather == 3 ? 140 : 80;
        for (int i = 0; i < drops; i++) {
            uint32_t h = (uint32_t)i * 2654435761u;
            double speed = snow ? 60 : 520;
            int dx = (int)((h >> 8) % (uint32_t)OG_MAX(1, vw));
            int dy = (int)fmod((double)(h % 1000) + a->now * speed * (.7 + (h & 7) * .08), (double)OG_MAX(1, vh));
            if (snow) ui_rect(ui, dx + (int)(sin(a->now + i) * 6), dy, 3, 3, 0xffffff, 200);
            else ui_rect(ui, dx, dy, 1, 12, 0xb8c8d8, 120);
        }
        if (n->weather == 3 && fmod(a->now, 7.0) < .08) ui_rect(ui, 0, 0, vw, vh, 0xffffff, 70);
    } else if (n->weather == 4) ui_rect(ui, 0, 0, vw, vh, 0xffa040, 18);
    for (int k = 0; k < OG_SITE_COUNT; k++) {
        OgSite s;
        og_site(here, k, &s);
        double d = hypot(s.x - a->body.position.x, s.z - a->body.position.z);
        if (d > 200 || d < s.half) continue;
        float sx, sy;
        if (cl_renderer_project(&a->renderer, (OgVec3){s.x, OG_CITY_GROUND + 16, s.z}, &sx, &sy)) {
            const char *label = og_site_name(k);
            int tw = ui_text_width(ui, label, 1.3f);
            int x = (int)(sx / ui->scale), y = (int)(sy / ui->scale);
            ui_round(ui, x - tw / 2 - 6, y - 4, tw + 12, 20, 5, 0x111b26, 180);
            ui_text(ui, x - tw / 2, y, label, 0xffffff, 1.3f);
        }
    }
    if (a->civ.battle) {
        ui_rect(ui, vw / 2 - 6, vh / 2, 13, 1, 0xffffff, 220);
        ui_rect(ui, vw / 2, vh / 2 - 6, 1, 13, 0xffffff, 220);
    }
    if (a->civ.activity) {
        const char *s = F("Time left: %.0f s", OG_MAX(0, a->civ.activity_end - a->now));
        ui_text(ui, vw / 2 - ui_text_width(ui, s, 1.5f) / 2, 108, s, 0xffd96b, 1.5f);
    }
    if (p->active && p->wanted)
        ui_text(ui, vw / 2 - 40, 8, F("Wanted %.*s", p->wanted, "*****"), 0xff6060, 1.5f);
    if (!a->settings.diagnostics) {
        ui_round(ui, 12, 70, 250, 40, 6, 0x111b26, 200);
        ui_rect(ui, 20, 80, 6, 20, colors[here], 256);
        ui_text(ui, 34, 76, F("%s  -  %s", n->name, n->capital), 0xffffff, 1.3f);
        ui_text(ui, 34, 94, F("Day %u  %s  %s%s", (unsigned)c->day, og_civ_season(c->day), og_civ_weather(n->weather),
                              n->festival ? "   Festival" : ""), 0xb9c8d6, 1.1f);
    }
    if (p->active) {
        int x = vw - 190, y = (a->hosting || a->joined) ? 100 : 70;
        ui_round(ui, x, y, 178, 40, 6, 0x111b26, 200);
        ui_text(ui, x + 12, y + 6, F("%u %s", (unsigned)p->wallet[here], n->code), 0x8de3a5, 1.3f);
        ui_text(ui, x + 12, y + 24, F("%s  HP %u", og_civ_job(p->job), p->health), 0xdce5ed, 1.1f);
        if (p->hunger < 25) ui_text(ui, x + 12, y + 46, "You are hungry", 0xffa060, 1.2f);
        if (p->quest) {
            const char *q = F("Contract: %s (%u)", og_civ_quest(p->quest), p->quest_amount);
            int tw = ui_text_width(ui, q, 1.1f);
            ui_round(ui, vw - tw - 28, y + 64, tw + 16, 20, 5, 0x111b26, 190);
            ui_text(ui, vw - tw - 20, y + 69, q, 0xffd96b, 1.1f);
        }
    }
}

void civ_world_map(App *a) {
    AppUI *ui = &a->ui;
    OgWorld *w = og_session_world(a->session);
    OgCiv *c = w->civ;
    int vw = (int)((float)a->renderer.width / ui->scale);
    int vh = (int)((float)a->renderer.height / ui->scale);
    ui_rect(ui, 0, 0, vw, vh, 0x0d141d, 245);
    int size = OG_MIN(vh - 100, vw - 300);
    if (size < 180) size = OG_MIN(vh - 80, vw - 24);
    int x = 24, y = 60;
    double extent = OG_COUNTRY_SIZE * 1.5, scale = 2 * extent / size;
#define WX(v) (x + (int)((extent - (v)) / scale))
#define WY(v) (y + (int)((extent - (v)) / scale))
    ui_text(ui, x, 20, "World map", 0xffffff, 3);
    for (int i = 0; i < OG_COUNTRIES; i++) {
        double cx, cz;
        og_country_center(i, &cx, &cz);
        CivCountry *n = &c->countries[i];
        int x0 = WX(cx + OG_COUNTRY_SIZE / 2), y0 = WY(cz + OG_COUNTRY_SIZE / 2);
        int cell = (int)(OG_COUNTRY_SIZE / scale);
        ui_rect(ui, x0, y0, cell, cell, colors[i], 110);
        for (int q = 0; q < CIV_PROVINCES; q++) {
            int qx = x0 + (q & 1) * cell / 2, qy = y0 + (q >> 1) * cell / 2;
            if (n->provinces[q] != i) ui_rect(ui, qx, qy, cell / 2, cell / 2, colors[n->provinces[q]], 170);
        }
        ui_rect(ui, x0, y0, cell, 1, 0xffffff, 160);
        ui_rect(ui, x0, y0, 1, cell, 0xffffff, 160);
        int city = (int)(OG_CITY_EDGE * 2 / scale);
        ui_rect(ui, WX(cx) - city / 2, WY(cz) - city / 2, city, city, 0x9aa1a6, 256);
        for (int k = 0; k < OG_SITE_COUNT; k++) {
            OgSite s;
            og_site(i, k, &s);
            ui_rect(ui, WX(s.x) - 2, WY(s.z) - 2, 5, 5, 0xffffff, 220);
        }
        int tw = ui_text_width(ui, n->name, 1.3f);
        ui_text(ui, WX(cx) - tw / 2, y0 + 6, n->name, 0xffffff, 1.3f);
    }
    float mx = (float)ui->in.mouse_x / ui->scale, my = (float)ui->in.mouse_y / ui->scale;
    if (mx >= x && my >= y && mx < x + size && my < y + size) {
        double wx = extent - (mx - x) * scale, wz = extent - (my - y) * scale;
        int i = og_country_at(wx, wz);
        OgSite s;
        const char *label = og_site_near(wx, wz, 30, &s) ? og_site_name(s.kind) : c->countries[i].name;
        int tw = ui_text_width(ui, label, 1.25f);
        int tx = OG_CLAMP((int)mx + 12, 4, OG_MAX(4, vw - tw - 12));
        ui_rect(ui, tx - 4, (int)my + 12, tw + 8, 20, 0x101820, 235);
        ui_text(ui, tx, (int)my + 16, label, 0xffffff, 1.25f);
        if (ui->in.mouse_pressed[0] && !ui->consumed_click) {
            ui->consumed_click = true;
            a->city.waypoint = true;
            a->city.waypoint_pos = (OgVec3){wx, og_world_height(w, wx, wz), wz};
            og_copy(a->city.waypoint_name, sizeof(a->city.waypoint_name), label);
        }
    }
    for (int i = 0; i < CIV_BUILDS; i++)
        if (c->builds[i].active) ui_rect(ui, WX(c->builds[i].x) - 2, WY(c->builds[i].z) - 2, 4, 4, 0xff9f40, 256);
    if (a->city.waypoint) ui_rect(ui, WX(a->city.waypoint_pos.x) - 4, WY(a->city.waypoint_pos.z) - 4, 9, 9, 0xffd34f, 256);
    ui_rect(ui, OG_CLAMP(WX(a->body.position.x), x, x + size) - 4, OG_CLAMP(WY(a->body.position.z), y, y + size) - 4,
            9, 9, 0x45c8ff, 256);
#undef WX
#undef WY
    int side = x + size + 24;
    if (side + 180 < vw) {
        ui->x = side; ui->y = y; ui->width = vw - side - 24;
    } else {
        ui->x = x; ui->y = y + size + 8; ui->width = size;
    }
    ui->panel_x = ui->x; ui->panel_y = ui->y; ui->panel_w = ui->width; ui->panel_h = size;
    ui->clip_top = ui->clip_bottom = 0;
    ui->content_height = 0;
    if (side + 180 < vw) {
        for (int i = 0; i < OG_COUNTRIES; i++) {
            ui_rect(ui, ui->x, ui->y + 2, 10, 10, colors[i], 256);
            ui_text(ui, ui->x + 18, ui->y + 2, F("%s (%s)", c->countries[i].name, c->countries[i].capital), 0xdce5ed, 1.2f);
            ui->y += 20;
        }
        ui->y += 10;
        ui_label(a, "White dots are landmarks. Orange dots are player buildings.");
    }
    if (ui_button(a, "City map")) { a->civ.world_map = false; return; }
    if (ui_button(a, "Close map")) app_screen(a, SCR_PLAY);
}

static void build_meshes(CivUI *u) {
    if (u->meshes) return;
    static const uint8_t mats[OG_COUNTRIES] = {CL_BLUE, CL_RED, CL_GREEN, CL_YELLOW, CL_PURPLE,
                                               CL_TEAL, CL_TERRACOTTA, CL_ORANGE, CL_BROWN};
    for (int i = 0; i < OG_COUNTRIES; i++) {
        ClMesh *f = &u->flags[i];
        cl_mesh_box(f, -.08f, 0, -.08f, .08f, 9, .08f, CL_SILVER, 128, 63);
        cl_mesh_box(f, .08f, 7.2f, -.03f, 2.6f, 8.8f, .03f, mats[i], 128, 63);
        cl_mesh_box(f, .08f, 7.8f, -.05f, 2.6f, 8.2f, .05f, mats[(i + 4) % OG_COUNTRIES], 128, 63);
        cl_mesh_shrink(f);
    }
    cl_mesh_box(&u->ball, -.15f, 0, -.15f, .15f, .3f, .15f, CL_WHITE, 128, 63);
    cl_mesh_shrink(&u->ball);
#define B(i, x0, y0, z0, x1, y1, z1, mat) cl_mesh_box(&u->props[i], x0, y0, z0, x1, y1, z1, mat, 128, 63)
    /* 0 dog, 1 cat, 2 horse */
    for (int i = 0; i < 3; i++) {
        float s = i == 0 ? 1.f : i == 1 ? .6f : 2.2f;
        uint8_t mat = i == 0 ? CL_BROWN : i == 1 ? CL_ORANGE : CL_CREAM;
        B(i, -.15f * s, .3f * s, -.35f * s, .15f * s, .6f * s, .35f * s, mat);
        B(i, -.12f * s, .5f * s, .3f * s, .12f * s, .78f * s, .55f * s, mat);
        for (int l = 0; l < 4; l++) {
            float lx = (l & 1 ? .1f : -.1f) * s, lz = (l & 2 ? .28f : -.28f) * s;
            B(i, lx - .04f * s, 0, lz - .04f * s, lx + .04f * s, .3f * s, lz + .04f * s, mat);
        }
    }
    /* 3 police car, 4 light bar */
    cl_build_car(&u->props[3], 3);
    B(3, -.95f, .45f, -1.2f, .95f, .8f, 1.1f, CL_DARK);
    B(4, -.5f, 1.48f, -.35f, 0, 1.62f, -.15f, CL_SIGNAL_RED);
    B(4, 0, 1.48f, -.35f, .5f, 1.62f, -.15f, CL_BLUE);
    for (uint32_t k = 0; k < u->props[4].tri_count; k++) u->props[4].tris[k].flags |= CL_TRI_EMISSIVE;
    /* 5 truck */
    B(5, -1.2f, .5f, -4, 1.2f, 3.4f, 2, CL_WHITE);
    B(5, -1.15f, .5f, 2.1f, 1.15f, 2.8f, 4, CL_BLUE);
    B(5, -1.0f, 1.8f, 3.95f, 1.0f, 2.6f, 4.05f, CL_GLASS_DARK);
    B(5, -1.25f, 0, -3.5f, 1.25f, .6f, 3.5f, CL_DARK);
    /* 6 tank */
    B(6, -1.6f, .3f, -3, 1.6f, 1.3f, 3, CL_GREEN);
    B(6, -1.8f, 0, -3.1f, -1.3f, .8f, 3.1f, CL_DARK);
    B(6, 1.3f, 0, -3.1f, 1.8f, .8f, 3.1f, CL_DARK);
    B(6, -1, 1.3f, -1.2f, 1, 2, 1.2f, CL_GREEN);
    B(6, -.1f, 1.55f, 1.2f, .1f, 1.75f, 4, CL_DARK);
    /* 7 airplane */
    B(7, -1.2f, -1.2f, -12, 1.2f, 1.2f, 12, CL_WHITE);
    B(7, -13, -.3f, -2, 13, .1f, 2, CL_SILVER);
    B(7, -.2f, 1, -12, .2f, 5, -9, CL_RED);
    B(7, -4, .5f, -12, 4, .8f, -10, CL_SILVER);
    /* 8 smoke puff */
    B(8, -1.5f, 0, -1.5f, 1.5f, 3, 1.5f, CL_CONCRETE);
    /* 9 festival stall */
    B(9, -1.5f, 0, -1, 1.5f, 1, 1, CL_BROWN);
    B(9, -1.7f, 2.3f, -1.2f, 1.7f, 2.5f, 1.2f, CL_RED);
    B(9, -1.5f, 1, -.9f, -1.4f, 2.3f, -.8f, CL_DARK);
    B(9, 1.4f, 1, -.9f, 1.5f, 2.3f, -.8f, CL_DARK);
    /* 10 tractor */
    B(10, -.7f, .5f, -1.5f, .7f, 1.3f, 1.5f, CL_RED);
    B(10, -.6f, 1.3f, -1.3f, .6f, 2.4f, -.2f, CL_GLASS_DARK);
    B(10, -1, 0, -1.6f, 1, 1.2f, -.4f, CL_DARK);
    /* 11 monument */
    B(11, -3, 0, -3, 3, 2, 3, CL_CONCRETE);
    B(11, -1, 2, -1, 1, 18, 1, CL_CREAM);
    B(11, -.5f, 18, -.5f, .5f, 20, .5f, CL_YELLOW);
    /* 12 ambulance */
    cl_build_car(&u->props[12], 3);
    B(12, -.9f, 1, -2, .9f, 2.2f, .3f, CL_WHITE);
    B(12, -.92f, 1.4f, -1.5f, .92f, 1.7f, -.3f, CL_RED);
    /* 13 bus */
    B(13, -1.25f, .4f, -5, 1.25f, 3, 5, CL_YELLOW);
    B(13, -1.27f, 1.6f, -4.6f, 1.27f, 2.6f, 4.6f, CL_GLASS_DARK);
    B(13, -1.2f, 0, -4, 1.2f, .5f, 4, CL_DARK);
    /* 14 firework */
    B(14, -.4f, -.4f, -.4f, .4f, .4f, .4f, CL_YELLOW);
    for (uint32_t k = 0; k < u->props[14].tri_count; k++) u->props[14].tris[k].flags |= CL_TRI_EMISSIVE;
    /* 15 sandbags */
    B(15, -2, 0, -.5f, 2, 1, .5f, CL_CREAM);
#undef B
    for (int i = 0; i < 16; i++) cl_mesh_shrink(&u->props[i]);
    static const uint8_t walls[CIV_BUILD_KINDS] = {CL_BROWN, CL_RED, CL_BROWN, CL_CONCRETE, CL_WHITE, CL_TERRACOTTA, CL_WHITE, CL_METAL};
    for (int i = 0; i < CIV_BUILD_KINDS; i++) {
        ClMesh *m = &u->builds[i];
        float h = og_civ_build_half(i), t = og_civ_build_height(i);
        if (i == 4) {
            cl_mesh_box(m, -.5f, -2, -.5f, .5f, t, .5f, CL_WHITE, 128, 63);
            cl_mesh_box(m, -.6f, t - .6f, -1, .6f, t + .6f, 1.5f, CL_WHITE, 128, 63);
            cl_mesh_box(m, -.2f, t - 7, 1.5f, .2f, t + 7, 1.7f, CL_SILVER, 128, 63);
            cl_mesh_box(m, -7, t - .2f, 1.5f, 7, t + .2f, 1.7f, CL_SILVER, 128, 63);
        } else if (i == 7) {
            cl_mesh_box(m, -h * .5f, -2, -h * .5f, h * .5f, t, h * .5f, walls[i], 128, 63);
            cl_mesh_box(m, -h, t, -h, h, t + 2, h, CL_GREEN, 128, 63);
        } else {
            cl_mesh_box(m, -h, -2, -h, h, t, h, walls[i], 128, 63);
            cl_mesh_box(m, -h - .3f, t, -h - .3f, h + .3f, t + .6f, h + .3f, CL_DARK, 128, 63);
            cl_mesh_box(m, -.7f, 0, h, .7f, 2.2f, h + .05f, CL_DARK, 128, 63);
            if (i == 6) cl_mesh_box(m, -1, t - 1.5f, h, 1, t - 1, h + .05f, CL_RED, 128, 63);
        }
        cl_mesh_shrink(m);
    }
    ClMesh *deer = &u->wildlife[0];
    cl_mesh_box(deer, -.25f, .8f, -.6f, .25f, 1.3f, .6f, CL_BROWN, 128, 63);
    cl_mesh_box(deer, -.12f, 1.2f, .5f, .12f, 1.8f, .8f, CL_BROWN, 128, 63);
    for (int l = 0; l < 4; l++) {
        float lx = l & 1 ? .15f : -.15f, lz = l & 2 ? .45f : -.45f;
        cl_mesh_box(deer, lx - .06f, 0, lz - .06f, lx + .06f, .8f, lz + .06f, CL_BROWN, 128, 63);
    }
    ClMesh *bird = &u->wildlife[1];
    cl_mesh_box(bird, -.5f, 0, -.1f, .5f, .05f, .1f, CL_DARK, 128, 63);
    cl_mesh_shrink(deer);
    cl_mesh_shrink(bird);
    u->meshes = true;
}

static void prop(App *a, int i, OgVec3 p, float yaw) {
    cl_renderer_mesh(&a->renderer, &a->civ.props[i], p, yaw, &a->assets.materials, false);
}

void civ_free(App *a) {
    for (int i = 0; i < OG_COUNTRIES; i++) cl_mesh_free(&a->civ.flags[i]);
    cl_mesh_free(&a->civ.ball);
    for (int i = 0; i < 16; i++) cl_mesh_free(&a->civ.props[i]);
    for (int i = 0; i < CIV_BUILD_KINDS; i++) cl_mesh_free(&a->civ.builds[i]);
    for (int i = 0; i < 2; i++) cl_mesh_free(&a->civ.wildlife[i]);
    a->civ.meshes = false;
}

static void person_at(App *a, unsigned v, OgVec3 p, float yaw, float anim) {
    int frame = OG_CLAMP((int)(fmodf(fabsf(anim), 6.2831853f) / 6.2831853f * CITY_CHAR_FRAMES), 0, CITY_CHAR_FRAMES - 1);
    cl_renderer_mesh(&a->renderer, &a->city.characters[v % CITY_CHAR_VARIANTS][frame], p, yaw, &a->assets.materials, false);
}

void civ_render(App *a, OgVec3 feet) {
    OgWorld *w = a->session ? og_session_world(a->session) : NULL;
    if (!w || !w->civ || !w->civ->rng || !a->city.meshes_ready) return;
    CivUI *u = &a->civ;
    build_meshes(u);
    OgCiv *c = w->civ;
    double range = (double)a->settings.render_distance * 16 + 8;
    int here = og_country_at(feet.x, feet.z);
    CivCountry *n = &c->countries[here];
    double cx, cz;
    og_country_center(here, &cx, &cz);
    /* National flags at the capital's central crossings and border posts. */
    static const double posts[][2] = {{12.5, 12.5}, {-12.5, -12.5}, {6, 790}, {6, -790}, {790, 6}, {-790, 6}};
    for (size_t i = 0; i < OG_ARRAY_LEN(posts); i++) {
        OgVec3 p = {cx + posts[i][0], 0, cz + posts[i][1]};
        if (hypot(p.x - feet.x, p.z - feet.z) > range) continue;
        p.y = og_world_height(w, p.x, p.z);
        cl_renderer_mesh(&a->renderer, &u->flags[n->controller], p, (float)a->city.time * .1f, &a->assets.materials, false);
    }
    float t = (float)a->city.time;
    for (int k = 0; k < OG_SITE_COUNT; k++) {
        OgSite s;
        og_site(here, k, &s);
        if (hypot(s.x - feet.x, s.z - feet.z) > range + s.half) continue;
        int count = k == OG_SITE_STADIUM ? 10 : 6;
        for (int i = 0; i < count; i++) {
            float ph = t * (k == OG_SITE_STADIUM ? .5f : .15f) + (float)i * 1.7f;
            double r = k == OG_SITE_STADIUM ? 14 : s.half * .8;
            OgVec3 p = {s.x + cos(ph) * r * (k == OG_SITE_STADIUM ? 1.8 : 1), OG_CITY_GROUND, s.z + sin(ph * 1.3f) * r * .8};
            if (k == OG_SITE_FORT) { p.x = s.x + s.half + 3; p.z = s.z - 25 + i * 10 + sin(ph) * 3; }
            if (k == OG_SITE_FACTORY) { p.x = s.x + s.half - 2; p.z = s.z - 25 + i * 10; }
            if (k == OG_SITE_MINE) { p.x = s.x - 10 + i * 4; p.z = s.z + 30 + sin(ph) * 2; }
            if (k == OG_SITE_FARM) { p.x = s.x - 10 + i * 5 + sin(ph) * 4; p.z = s.z - 10 + i * 4; }
            person_at(a, (unsigned)(k == OG_SITE_STADIUM ? (i & 1 ? 1 : 2) : k + 1), p, ph, t * 6 + (float)i);
        }
        if (k == OG_SITE_STADIUM && u->soccer) {
            cl_renderer_mesh(&a->renderer, &u->ball, u->soccer_ball, t, &a->assets.materials, false);
        } else if (k == OG_SITE_STADIUM) {
            OgVec3 b = {s.x + sin(t * .7f) * 24, OG_CITY_GROUND + fabs(sin(t * 3)) * .8, s.z + cos(t * .9f) * 12};
            cl_renderer_mesh(&a->renderer, &u->ball, b, t, &a->assets.materials, false);
        }
        if (k == OG_SITE_FACTORY)
            for (int i = 0; i < 5; i++) {
                double rise = fmod(t * 2.0 + i * 3.0, 15.0);
                prop(a, 8, (OgVec3){s.x + 18 + rise * .4, OG_CITY_GROUND + 30 + rise, s.z + 10}, t * .2f);
            }
        if (k == OG_SITE_FARM) prop(a, 10, (OgVec3){s.x + sin(t * .1) * 15, OG_CITY_GROUND, s.z + 20}, cos(t * .1) > 0 ? 1.5708f : -1.5708f);
        if (k == OG_SITE_FORT) {
            prop(a, 6, (OgVec3){s.x + 15, OG_CITY_GROUND, s.z - 6}, 1.5708f);
            prop(a, 6, (OgVec3){s.x + 15, OG_CITY_GROUND, s.z + 6}, 1.5708f);
        }
    }

    bool war = false;
    for (int i = 0; i < OG_COUNTRIES; i++) if (n->relation[i] == CIV_REL_WAR) war = true;

    /* Highway traffic between capitals. */
    for (int axis = 0; axis < 2; axis++) {
        for (int i = 0; i < 8; i++) {
            int dir = i & 1 ? 1 : -1;
            double base = axis ? feet.x : feet.z;
            double rel = fmod(t * 14.0 * dir + i * 50.0 - base, 400.0);
            if (rel < 0) rel += 400.0;
            double along = base + rel - 200.0;
            double lane = dir * 2.0;
            OgVec3 p = axis ? (OgVec3){along, 0, cz + lane} : (OgVec3){cx - lane, 0, along};
            if (hypot(p.x - feet.x, p.z - feet.z) > range || og_city_contains(p.x, p.z)) continue;
            if (!og_city_country_road(p.x, p.z)) continue;
            p.y = og_world_height(w, p.x, p.z);
            float yaw = axis ? (float)(dir * 1.5708) : (dir > 0 ? 0 : 3.14159f);
            prop(a, war && i % 3 == 0 ? 6 : i % 4 == 1 ? 13 : 5, p, yaw);
        }
    }

    /* Aircraft crossing the sky. */
    double flight = fmod(t * 40.0, 3000.0) - 1500.0;
    prop(a, 7, (OgVec3){cx + flight, OG_CITY_GROUND + 140, cz + 120}, 1.5708f);

    if (n->wonders) {
        OgVec3 p = {cx + 20, 0, cz + OG_CITY_EDGE + 30};
        if (hypot(p.x - feet.x, p.z - feet.z) < range) {
            p.y = og_world_height(w, p.x, p.z);
            prop(a, 11, p, 0);
        }
    }
    if (n->festival) {
        for (int i = 0; i < 6; i++) {
            OgVec3 p = {cx + 12.5, OG_CITY_GROUND, cz + 25 + i * 7};
            if (hypot(p.x - feet.x, p.z - feet.z) < range) prop(a, 9, p, 1.5708f);
        }
        if (a->renderer.night > .3f)
            for (int i = 0; i < 16; i++) {
                double phase = fmod(t, 3.0);
                double ang = i * .3927;
                prop(a, 14, (OgVec3){cx + cos(ang) * phase * 8, OG_CITY_GROUND + 60 + sin(ang * 2) * phase * 4,
                                     cz + sin(ang) * phase * 8}, 0);
            }
    }
    if (war) {
        for (int i = 0; i < 4; i++) {
            OgVec3 p = {cx + (i & 1 ? 14 : -14), OG_CITY_GROUND, cz + (i & 2 ? 300 : -300)};
            if (hypot(p.x - feet.x, p.z - feet.z) > range) continue;
            prop(a, 15, p, 0);
            person_at(a, 6, (OgVec3){p.x, p.y, p.z + 1.5}, 0, 0);
        }
    }
    if (n->epidemic) {
        OgVec3 p = {cx + 8.7, OG_CITY_GROUND, cz - 30};
        if (hypot(p.x - feet.x, p.z - feet.z) < range) prop(a, 12, p, 0);
    }

    for (int i = 0; i < CIV_BUILDS; i++) {
        CivBuild *b = &c->builds[i];
        if (!b->active || hypot(b->x - feet.x, b->z - feet.z) > range) continue;
        OgVec3 p = {b->x, og_world_height(w, b->x, b->z), b->z};
        cl_renderer_mesh(&a->renderer, &u->builds[b->kind], p, b->turn * 1.5708f, &a->assets.materials, false);
    }

    /* People relaxing in nearby parks. */
    int32_t bx = (int32_t)floor(feet.x / 80), bz = (int32_t)floor(feet.z / 80);
    for (int dz = -1; dz <= 1; dz++) for (int dx = -1; dx <= 1; dx++) {
        if (!og_city_block(bx + dx, bz + dz) || !og_city_park(w->seed, bx + dx, bz + dz)) continue;
        int crowd = a->renderer.night > .5f ? 2 : 6;
        for (int i = 0; i < crowd; i++) {
            double ph = t * .08 + i * 1.3;
            double along = (i < 3 ? 25 : 55) + sin(ph) * 8;
            bool xaxis = i & 1;
            OgVec3 p = {(bx + dx) * 80 + (xaxis ? along : 40 + (i - 3) * .4), OG_CITY_GROUND + .04,
                        (bz + dz) * 80 + (xaxis ? 40 + (i - 3) * .4 : along)};
            float dir = cos(ph) > 0 ? 0 : 3.14159f;
            person_at(a, (unsigned)(i + 1), p, xaxis ? 1.5708f - dir : dir, t * 4 + (float)i);
        }
    }

    /* Wildlife wanders the countryside on a fixed grid. */
    int32_t gx = (int32_t)floor(feet.x / 64), gz = (int32_t)floor(feet.z / 64);
    for (int dz = -1; dz <= 1; dz++) for (int dx = -1; dx <= 1; dx++) {
        uint64_t h = og_city_hash(w->seed, gx + dx, gz + dz, 991);
        if (h % 3) continue;
        double ph = t * .15 + (double)(h % 100);
        OgVec3 p = {(gx + dx) * 64 + 32 + cos(ph) * 12, 0, (gz + dz) * 64 + 32 + sin(ph) * 12};
        if (og_city_contains(p.x, p.z) || og_city_country_road(p.x, p.z) || og_site_near(p.x, p.z, 5, NULL)) continue;
        p.y = og_world_height(w, p.x, p.z);
        if (p.y < 1) continue;
        cl_renderer_mesh(&a->renderer, &u->wildlife[0], p, (float)atan2(-sin(ph), cos(ph)), &a->assets.materials, false);
    }
    for (int i = 0; i < 6; i++) {
        double ph = t * .3 + i;
        OgVec3 p = {feet.x + cos(ph) * 40 + i * 3, feet.y + 30 + i, feet.z + sin(ph) * 40};
        cl_renderer_mesh(&a->renderer, &u->wildlife[1], p, (float)ph, &a->assets.materials, false);
    }

    if (u->battle)
        for (int i = 0; i < 6; i++)
            if (u->foe_hp[i] > 0)
                person_at(a, 1, u->foes[i], (float)atan2(feet.x - u->foes[i].x, feet.z - u->foes[i].z), t * 7 + (float)i);

    int me = me_index(a);
    if (me >= 0) {
        CivPlayer *pl = &c->players[me];
        if (pl->pet && !a->city.driving && u->pet_placed) prop(a, pl->pet - 1, u->pet_pos, u->pet_yaw);
        if (u->police_active) {
            prop(a, 3, u->police_pos, u->police_yaw);
            if (fmod(t, .5) < .25) prop(a, 4, u->police_pos, u->police_yaw);
        }
    }
}
