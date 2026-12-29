/* The economy and society in an honest world. test_hostile_* do the same with odd worlds. */
#include "og/city.h"
#include "og/civ.h"
#include "og/platform.h"
#include "og/world.h"

static int failures, checks;
#define CHECK(c) do { checks++; if (!(c)) { if (failures++ < 40) \
    fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #c); } } while (0)

static bool make_world(OgWorld *w, uint64_t seed) {
    static const uint8_t bytes[32] = {7, 9};
    OgIdentity me;
    if (!og_identity_from_seed(&me, bytes, "Mia") || !og_world_init(w, "Economy", seed, &me)) return false;
    og_civ_ensure_players(w);
    return w->civ->players[0].active != 0;
}

/* One day takes half a minute, so these are 40 hours. Everything stays within its limits,
 * and no country dies out or goes broke for good. */
static void test_years(void) {
    for (uint64_t seed = 1; seed <= 4; seed++) {
        OgWorld w;
        CHECK(make_world(&w, seed));
        const OgCiv *c = w.civ;
        int companies = 0, rich = 0;
        for (int day = 0; day < 5000; day++) {
            og_civ_day(&w);
            CHECK(og_civ_validate(c, w.member_count));
        }
        for (int i = 0; i < CIV_COMPANIES; i++) companies += c->companies[i].active;
        for (int i = 0; i < OG_COUNTRIES; i++) {
            CHECK(c->countries[i].population > 10000);
            rich += c->countries[i].treasury > 0;
        }
        CHECK(companies > CIV_COMPANIES / 2 && rich > OG_COUNTRIES / 2);
        og_world_free(&w);
    }
}

/* Nobody carries more than allowed, and luck does not decide whether something is possible. */
static void test_gathering(void) {
    OgWorld w;
    CHECK(make_world(&w, 5));
    OgMember *m = &w.members[0];
    CivPlayer *p = &w.civ->players[0];
    const CivAction forage = {CIV_OP_FORAGE, 0, 0, 0, 0, "", -1}, gather = {CIV_OP_GATHER, 0, 0, 0, 0, "", -1};
    const char *why = "";
    OgSite mine = {0};
    for (int i = 0; i < OG_COUNTRIES && mine.kind != OG_SITE_MINE; i++) og_site(i, OG_SITE_MINE, &mine);
    CHECK(mine.kind == OG_SITE_MINE);
    for (int i = 0; i < 300; i++) {
        w.civ->rng = (uint64_t)i + 1;
        m->life.energy = 100;
        p->cooldown = 0;
        m->x = m->z = 5000;
        p->goods[CIV_FOOD] = 4999;
        CHECK(og_civ_apply(&w, 0, &forage, &why) && p->goods[CIV_FOOD] == 5000);

        m->x = mine.x;
        m->z = mine.z;
        p->goods[CIV_ORE] = 5000;
        p->goods[CIV_FUEL] = 0;
        CHECK(og_civ_apply(&w, 0, &gather, &why) && p->goods[CIV_ORE] == 5000 && p->goods[CIV_FUEL] > 0);
        p->goods[CIV_FUEL] = 5000;
        CHECK(!og_civ_apply(&w, 0, &gather, &why));
        CHECK(og_civ_validate(w.civ, w.member_count));
    }
    og_world_free(&w);
}

int main(void) {
    test_years();
    test_gathering();
    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
