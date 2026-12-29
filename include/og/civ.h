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

enum {
    CIV_JOB_NONE, CIV_JOB_WORKER, CIV_JOB_SOLDIER, CIV_JOB_ATHLETE, CIV_JOB_OFFICIAL,
    CIV_JOB_POLICE, CIV_JOB_DOCTOR, CIV_JOB_TEACHER, CIV_JOB_SCIENTIST, CIV_JOB_ARTIST,
    CIV_JOB_JOURNALIST, CIV_JOB_ENGINEER, CIV_JOB_COUNT
};

#define CIV_GUILDS 16
#define CIV_PROPERTIES 4
#define CIV_WONDERS 6
#define CIV_MILESTONES 16
#define CIV_HISTORY 24
#define CIV_BONDS 4
#define CIV_BUILDS 64
#define CIV_BUILD_KINDS 8
#define CIV_TREATIES 12
#define CIV_MEDIA 6
#define CIV_ROUTES 16
#define CIV_COLLECTIBLES 8
#define CIV_AUCTIONS 8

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
    uint8_t pollution;
    uint8_t tourism;
    uint8_t corruption;
    uint8_t happiness;
    uint8_t religion;
    uint8_t epidemic;
    uint8_t wonders;    /* bitmask of completed wonders */
    uint8_t wonder;     /* wonder under construction + 1 */
    uint16_t wonder_progress;
    uint16_t sanctions; /* bitmask of sanctioned countries */
    uint16_t price_history[CIV_HISTORY]; /* food price index */
    uint8_t parties[3];   /* support for three political parties */
    uint8_t ruling_party;
    uint8_t energy_mix;
    uint8_t space;
    uint8_t navy;
    uint8_t airforce;
    uint16_t index;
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
    uint8_t research;
    uint8_t brand;
    uint8_t export_to; /* country + 1 */
    uint8_t strike;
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
    uint8_t guild;
    uint8_t children;
    uint8_t married;
    uint8_t happiness;
    uint8_t fitness;
    uint8_t fame;
    uint8_t age;
    uint8_t insurance;
    uint8_t property_country[CIV_PROPERTIES]; /* country + 1 */
    uint8_t property_kind[CIV_PROPERTIES];
    uint8_t bond_country[CIV_BONDS];          /* country + 1 */
    uint8_t bond_days[CIV_BONDS];
    uint32_t bond_value[CIV_BONDS];
    uint16_t milestones;
    uint16_t visited;
    uint8_t license;
    uint8_t pet;
    uint8_t outfit;
    uint16_t art;
    uint16_t inventions;
    uint32_t bounty;
    uint8_t degree;
    uint8_t hunger;
    uint8_t credit;
    uint8_t party;
    uint8_t office;
    uint8_t medals;
    uint8_t pension;
    uint32_t pension_fund;
    uint8_t spouse_player; /* member + 1 */
    uint8_t proposal;      /* member + 1 who proposed */
    uint16_t contracts;
    uint8_t collection[CIV_COLLECTIBLES];
    uint8_t stress;
    uint8_t home_style;
    uint16_t charity;
    uint8_t citizenship2; /* country + 1 */
    uint8_t title;
} CivPlayer;

typedef struct {
    uint8_t active;
    uint8_t item;
    uint8_t bidder; /* member or CIV_NONE */
    uint8_t days;
    uint32_t bid;
} CivAuction;

typedef struct {
    uint8_t active;
    uint8_t leader;
    uint8_t country;
    uint8_t kind;
    uint8_t level;
    uint32_t funds;
    uint16_t prestige;
    char name[CIV_NAME];
} CivGuild;

typedef struct {
    uint8_t active;
    uint8_t owner;
    uint8_t kind;
    uint8_t level;
    int32_t x, z;
    uint8_t turn;
} CivBuild;

typedef struct {
    uint8_t active;
    uint8_t kind;
    uint8_t proposer;
    uint16_t members; /* bitmask of countries */
    uint16_t days;
} CivTreaty;

typedef struct {
    uint8_t owner;
    uint8_t country;
    uint8_t audience;
    uint8_t stance;
    char name[CIV_NAME];
} CivMedia;

typedef struct {
    uint8_t active;
    uint8_t owner;
    uint8_t from, to, good;
    uint16_t volume;
    uint32_t profit;
} CivRoute;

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
    CivGuild guilds[CIV_GUILDS];
    CivBuild builds[CIV_BUILDS];
    CivTreaty treaties[CIV_TREATIES];
    CivMedia media[CIV_MEDIA];
    CivRoute routes[CIV_ROUTES];
    uint8_t climate;
    CivAuction auctions[CIV_AUCTIONS];
    uint32_t collectible_value[CIV_COLLECTIBLES];
    uint8_t holiday;
    uint8_t cycle;      /* global economic cycle 0..100 */
    uint8_t olympics;
    uint16_t medals[OG_COUNTRIES];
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
    CIV_OP_CAREER, CIV_OP_DUTY,
    CIV_OP_GUILD_CREATE, CIV_OP_GUILD_JOIN, CIV_OP_GUILD_LEAVE, CIV_OP_GUILD_FUND, CIV_OP_GUILD_UPGRADE,
    CIV_OP_MARRY, CIV_OP_DIVORCE, CIV_OP_CHILD, CIV_OP_FAMILY_TIME,
    CIV_OP_EXERCISE, CIV_OP_RELAX, CIV_OP_PET, CIV_OP_OUTFIT, CIV_OP_INSURE, CIV_OP_LICENSE,
    CIV_OP_PROPERTY_BUY, CIV_OP_PROPERTY_SELL,
    CIV_OP_BOND,
    CIV_OP_RESEARCH, CIV_OP_ADVERTISE, CIV_OP_EXPORT, CIV_OP_ACQUIRE, CIV_OP_RELOCATE,
    CIV_OP_SANCTION, CIV_OP_WONDER, CIV_OP_REFORM, CIV_OP_PARDON, CIV_OP_SUBSIDY, CIV_OP_CLEANUP,
    CIV_OP_CREATE_ART, CIV_OP_INVENT, CIV_OP_TOUR, CIV_OP_VOLUNTEER, CIV_OP_WORSHIP,
    CIV_OP_BOUNTY, CIV_OP_HUNT, CIV_OP_BRIBE, CIV_OP_SMUGGLE,
    CIV_OP_OLYMPICS, CIV_OP_RACE, CIV_OP_CASINO,
    CIV_OP_GO_HOME, CIV_OP_SPY, CIV_OP_FORTIFY, CIV_OP_ARREST, CIV_OP_ESCAPE,
    CIV_OP_BUILD, CIV_OP_DEMOLISH, CIV_OP_BUILD_UPGRADE, CIV_OP_CHOP,
    CIV_OP_ACTIVITY,
    CIV_OP_EAT, CIV_OP_DEGREE, CIV_OP_JOIN_PARTY, CIV_OP_VOTE, CIV_OP_OFFICE,
    CIV_OP_PENSION, CIV_OP_PROPOSE, CIV_OP_ACCEPT,
    CIV_OP_TREATY, CIV_OP_TREATY_JOIN, CIV_OP_TREATY_LEAVE,
    CIV_OP_MEDIA_BUY, CIV_OP_MEDIA_STANCE,
    CIV_OP_ROUTE, CIV_OP_ROUTE_CLOSE,
    CIV_OP_ENERGY, CIV_OP_SPACE, CIV_OP_NAVY, CIV_OP_AIRFORCE, CIV_OP_AIRSTRIKE,
    CIV_OP_GIFT_GOODS, CIV_OP_TRANSFER_COMPANY, CIV_OP_HIRE_PLAYER, CIV_OP_HURT, CIV_OP_FISH, CIV_OP_FORAGE,
    CIV_OP_MERGE, CIV_OP_FRANCHISE, CIV_OP_SUPPLY, CIV_OP_CONVERT_ALL, CIV_OP_SELL_ALL,
    CIV_OP_TAXI, CIV_OP_HOTEL, CIV_OP_SITE_TRIP,
    CIV_OP_BID, CIV_OP_SELL_COLLECTIBLE, CIV_OP_THERAPY, CIV_OP_DECORATE,
    CIV_OP_CHARITY, CIV_OP_DUAL_CITIZEN, CIV_OP_TITLE, CIV_OP_HOLIDAY,
    CIV_OP_SPONSOR, CIV_OP_SELL_TEAM, CIV_OP_SELL_CAR, CIV_OP_SELL_MEDIA, CIV_OP_RENAME_COMPANY,
    CIV_OP_WHOLESALE, CIV_OP_LOBBY, CIV_OP_PROTEST, CIV_OP_AUDIT,
    CIV_OP_RETIRE, CIV_OP_INHERIT, CIV_OP_TEACH_CHILD, CIV_OP_CABIN_REST,
    CIV_OP_CONCERT, CIV_OP_MUSEUM, CIV_OP_EXHIBIT, CIV_OP_TOURNAMENT, CIV_OP_COACH,
    CIV_OP_EMBASSY, CIV_OP_LIBERATE, CIV_OP_DISBAND, CIV_OP_WAR_BONDS, CIV_OP_VASSAL,
    CIV_OP_GOV_CONTRACT, CIV_OP_IMPORT, CIV_OP_RECYCLE,
    CIV_OP_INDEX_FUND, CIV_OP_BAILOUT, CIV_OP_NATIONALIZE, CIV_OP_PRIVATIZE,
    CIV_OP_GUILD_PROJECT, CIV_OP_GUILD_PAYOUT, CIV_OP_GUILD_KICK,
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
const char *og_civ_property(int k);
uint32_t og_civ_property_cost(int k);
const char *og_civ_guild_kind(int k);
const char *og_civ_wonder(int k);
const char *og_civ_milestone(int k);
const char *og_civ_religion(int k);
const char *og_civ_season(uint32_t day);
const char *og_civ_pet(int k);
const char *og_civ_outfit(int k);
const char *og_civ_build(int k);
void og_civ_build_cost(int k, int *timber, int *steel);
float og_civ_build_half(int k);
float og_civ_build_height(int k);
const char *og_civ_party(int k);
const char *og_civ_office(int k);
const char *og_civ_degree(int k);
const char *og_civ_treaty(int k);
const char *og_civ_collectible(int k);
const char *og_civ_title(int k);
const char *og_civ_holiday(int k);
uint32_t og_civ_local(const OgCiv *c, int country, uint32_t base);

#endif
