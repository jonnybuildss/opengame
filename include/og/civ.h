#ifndef OG_CIV_H
#define OG_CIV_H

#include "og/city.h"

/* Persistent simulation of countries, economies, companies and society. */

#define CIV_GOODS 10
#define CIV_COMPANIES 72
#define CIV_NEWS 16
#define CIV_HOLDINGS 8
#define CIV_ORDERS 32
#define CIV_PROVINCES 4
#define CIV_TEAMS 9
#define CIV_NAME 24
#define CIV_NONE 255

enum {
    CIV_FOOD, CIV_TIMBER, CIV_ORE, CIV_FUEL, CIV_STEEL,
    CIV_TEXTILES, CIV_ELECTRONICS, CIV_VEHICLES, CIV_MEDICINE, CIV_ARMS
};

enum {
    CIV_IND_FARM, CIV_IND_FORESTRY, CIV_IND_MINING, CIV_IND_ENERGY, CIV_IND_STEELWORKS,
    CIV_IND_MILL, CIV_IND_TECH, CIV_IND_AUTO, CIV_IND_PHARMA, CIV_IND_DEFENSE,
    CIV_IND_RETAIL, CIV_IND_BANK, CIV_IND_COUNT
};

enum { CIV_GOV_REPUBLIC, CIV_GOV_MONARCHY, CIV_GOV_FEDERATION, CIV_GOV_COUNCIL, CIV_GOV_COUNT };

enum { CIV_REL_NEUTRAL, CIV_REL_TRADE, CIV_REL_ALLIANCE, CIV_REL_WAR };

enum {
    CIV_LAW_FREE_TRADE = 1, CIV_LAW_WELFARE = 2, CIV_LAW_CONSCRIPTION = 4,
    CIV_LAW_OPEN_BORDERS = 8, CIV_LAW_PUBLIC_SCHOOLS = 16, CIV_LAW_ALL = 31
};

enum { CIV_JOB_NONE, CIV_JOB_WORKER, CIV_JOB_SOLDIER, CIV_JOB_ATHLETE, CIV_JOB_OFFICIAL };

enum { CIV_SKILL_TRADE, CIV_SKILL_INDUSTRY, CIV_SKILL_COMBAT, CIV_SKILL_SPORT, CIV_SKILL_POLITICS, CIV_SKILLS };

typedef struct {
    char name[CIV_NAME];
    char capital[CIV_NAME];
    char currency[CIV_NAME];
    char code[4];
    char language[CIV_NAME];
    char culture[CIV_NAME];
    char leader[CIV_NAME];
    uint8_t government;
    uint8_t ruler;      /* member index of a player ruler, or CIV_NONE */
    uint8_t candidate;  /* member running in the next election */
    uint8_t tax;        /* percent */
    uint8_t tariff;     /* percent */
    uint8_t laws;
    uint8_t stability;  /* 0..100 */
    uint8_t approval;
    uint8_t education;
    uint8_t health;
    uint8_t culture_level;
    uint8_t tech;
    uint8_t infrastructure;
    uint8_t crime;
    uint8_t interest;   /* percent per 30 days */
    uint8_t controller; /* country controlling this territory */
    uint8_t provinces[CIV_PROVINCES]; /* controlling country of each province */
    uint32_t population;
    uint32_t treasury;
    uint32_t debt;
    uint32_t army;
    uint32_t gdp;
    uint16_t rate;      /* value of one unit in thousandths of the base unit */
    uint16_t inflation; /* tenths of a percent */
    uint16_t unemployment;
    uint16_t election_in;
    uint32_t stock[CIV_GOODS];
    uint16_t price[CIV_GOODS];
    uint8_t relation[OG_COUNTRIES];
    int8_t opinion[OG_COUNTRIES];
    uint8_t war_days[OG_COUNTRIES];
    uint8_t festival;
    uint8_t weather;
} CivCountry;

typedef struct {
    char name[CIV_NAME];
    uint8_t active;
    uint8_t country;
    uint8_t industry;
    uint8_t owner;      /* member index or CIV_NONE */
    uint8_t level;
    uint8_t listed;
    uint16_t workers;
    uint16_t wage;
    uint32_t cash;
    uint32_t revenue;
    uint32_t profit;
    uint16_t share_price;
    uint16_t shares;    /* total shares outstanding */
    uint16_t output;
    uint8_t morale;
    uint8_t age;
} CivCompany;

typedef struct {
    char name[CIV_NAME];
    uint8_t country;
    uint8_t owner;
    uint8_t rating;
    uint8_t wins, losses, draws;
    uint8_t titles;
    uint32_t budget;
    uint8_t last_for, last_against, last_opponent;
} CivTeam;

typedef struct {
    uint8_t active;
    uint8_t citizenship;
    uint8_t job;
    uint8_t employer;   /* company index */
    uint8_t rank;
    uint8_t reputation;
    uint8_t health;
    uint8_t wanted;
    uint8_t home;       /* country of owned home or CIV_NONE */
    uint8_t home_level;
    uint8_t car_model;
    uint8_t team;
    uint8_t partner;
    uint8_t friends;
    uint8_t education;
    uint8_t skills[CIV_SKILLS];
    uint8_t languages[OG_COUNTRIES];
    uint32_t wallet[OG_COUNTRIES];
    uint32_t savings;
    uint32_t loan;
    uint16_t goods[CIV_GOODS];
    uint8_t holding_company[CIV_HOLDINGS];
    uint16_t holding_shares[CIV_HOLDINGS];
    uint16_t cooldown;
    uint16_t kills;
    uint16_t goals;
    uint16_t achievements;
    uint8_t quest;
    uint8_t quest_target;
    uint16_t quest_amount;
    uint32_t quest_reward;
    uint8_t jail;
} CivPlayer;

typedef struct {
    uint8_t active;
    uint8_t seller;
    uint8_t country;
    uint8_t good;
    uint16_t quantity;
    uint16_t price;
} CivOrder;

typedef struct {
    uint32_t day;
    char text[80];
} CivNews;

struct OgCiv {
    uint32_t day;
    uint64_t rng;
    uint16_t season;
    uint8_t champion;
    uint8_t news_count;
    CivCountry countries[OG_COUNTRIES];
    CivCompany companies[CIV_COMPANIES];
    CivTeam teams[CIV_TEAMS];
    CivPlayer players[OG_MAX_MEMBERS];
    CivOrder orders[CIV_ORDERS];
    CivNews news[CIV_NEWS];
};

typedef enum {
    CIV_OP_JOIN = 1,
    CIV_OP_DEPOSIT, CIV_OP_WITHDRAW, CIV_OP_EXCHANGE,
    CIV_OP_BUY, CIV_OP_SELL,
    CIV_OP_WORK, CIV_OP_TAKE_JOB, CIV_OP_QUIT,
    CIV_OP_FOUND, CIV_OP_INVEST, CIV_OP_DIVIDEND, CIV_OP_HIRE, CIV_OP_FIRE,
    CIV_OP_UPGRADE, CIV_OP_LIST, CIV_OP_CLOSE, CIV_OP_WAGE,
    CIV_OP_BUY_SHARES, CIV_OP_SELL_SHARES,
    CIV_OP_SAVE, CIV_OP_UNSAVE, CIV_OP_BORROW, CIV_OP_REPAY,
    CIV_OP_CITIZENSHIP, CIV_OP_CAMPAIGN, CIV_OP_TAX, CIV_OP_TARIFF, CIV_OP_LAW,
    CIV_OP_DIPLOMACY, CIV_OP_RECRUIT, CIV_OP_FUND, CIV_OP_RESIGN, CIV_OP_REBEL,
    CIV_OP_ENLIST, CIV_OP_FIGHT,
    CIV_OP_TRYOUT, CIV_OP_MATCH, CIV_OP_BUY_TEAM, CIV_OP_TRAIN_TEAM, CIV_OP_BET,
    CIV_OP_LEARN, CIV_OP_STUDY, CIV_OP_SOCIALIZE, CIV_OP_FESTIVAL, CIV_OP_DONATE,
    CIV_OP_BUY_HOME, CIV_OP_SELL_HOME, CIV_OP_BUY_CAR,
    CIV_OP_TRAVEL, CIV_OP_GATHER, CIV_OP_CRAFT,
    CIV_OP_STEAL, CIV_OP_PAY_FINE, CIV_OP_HEAL,
    CIV_OP_ORDER, CIV_OP_FILL, CIV_OP_CANCEL_ORDER,
    CIV_OP_PAY_PLAYER,
    CIV_OP_QUEST, CIV_OP_QUEST_DONE, CIV_OP_QUEST_DROP,
    CIV_OP_PRINT_MONEY, CIV_OP_INTEREST,
    CIV_OP_COUNT
} CivOp;

typedef struct {
    uint8_t op;
    int32_t x, y, z;
    uint32_t amount;
    const char *text;
    int target; /* member index or -1 */
} CivAction;

void og_civ_init(OgCiv *c, uint64_t seed);
void og_civ_ensure_players(OgWorld *w);
void og_civ_day(OgWorld *w);
bool og_civ_validate(const OgCiv *c, int members);
void og_civ_encode(const OgCiv *c, OgWriter *w);
bool og_civ_decode(OgCiv *c, OgReader *r);

/* Apply an action. On failure the world may be partially modified. */
bool og_civ_apply(OgWorld *w, int actor, const CivAction *a, const char **reason);

const char *og_civ_good(int g);
const char *og_civ_industry(int i);
int og_civ_industry_output(int i);
const char *og_civ_government(int g);
const char *og_civ_relation(int r);
const char *og_civ_job(int j);
const char *og_civ_skill(int s);
const char *og_civ_law(int bit);
const char *og_civ_weather(int w);
const char *og_civ_quest(int q);
const char *og_civ_car(int m);
int og_civ_player_country(const OgWorld *w, int actor);
uint32_t og_civ_price(const OgCiv *c, int country, int good);
uint32_t og_civ_convert(const OgCiv *c, int from, int to, uint32_t amount);
uint32_t og_civ_net_worth(const OgWorld *w, int actor);
void og_civ_word(uint64_t seed, int language, int word, char *out, size_t cap);
void og_civ_phrase(const OgWorld *w, int country, int phrase, char *out, size_t cap);
int og_civ_shop_price(const OgWorld *w, int actor, int item);

#endif
