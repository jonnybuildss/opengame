#ifndef OG_CITY_H
#define OG_CITY_H
#include "og/world.h"

#define OG_CITY_BLOCK 80
#define OG_CITY_MIN (-4)
#define OG_CITY_MAX 3
#define OG_CITY_EDGE 320
#define OG_CITY_GROUND 8
#define OG_ROAD_HALF 10.0
#define OG_SIDEWALK_OUTER 14.0
#define OG_CAR_MAX_SPEED 32.0
#define OG_CAR_MAX_REVERSE 8.0
#define OG_CITY_BOXES 24
#define OG_CITY_PROPS 80
/* The world holds nine countries on a 3x3 grid, each with one capital city. */
#define OG_COUNTRIES 9
#define OG_COUNTRY_BLOCKS 20
#define OG_COUNTRY_SIZE (OG_COUNTRY_BLOCKS * OG_CITY_BLOCK)

/* Landmark sites outside each capital, placed in the countryside. */
enum { OG_SITE_FARM = 0, OG_SITE_MINE, OG_SITE_FACTORY, OG_SITE_STADIUM, OG_SITE_FORT, OG_SITE_COUNT };
typedef struct {
    int country;
    int kind;
    double x, z;
    float half;
} OgSite;

typedef enum {
    OG_BLD_APARTMENT = 0,
    OG_BLD_OFFICE,
    OG_BLD_SHOP,
    OG_BLD_CAFE,
    OG_BLD_RESTAURANT
} OgBuildingType;

typedef struct {
    int32_t bx, bz;
    int slot;
    uint8_t type;
    bool enterable;
    int facing;
    double x, z; /* center of the front facade */
    float width, depth, height;
    int floors;
    uint64_t hash;
    const char *name;
} OgBuilding;

enum { OG_PROP_TREE = 1, OG_PROP_LAMP, OG_PROP_BENCH, OG_PROP_SIGNAL, OG_PROP_PLANTER, OG_PROP_BIN };

typedef struct {
    double x, z;
    float yaw;
    uint8_t type, variant;
} OgCityProp;

typedef struct {
    int32_t bx, bz;
    int slot;
    OgVec3 position;
    float yaw;
    uint8_t color;
    int owner; /* member holding this car, or -1 for an original parked car */
    bool driving;
} OgCar;

typedef struct {
    OgVec3 position;
    float yaw;
    double speed;
    bool collided;
} OgDrive;

enum { OG_ITEM_COFFEE, OG_ITEM_MEAL, OG_ITEM_GROCERIES, OG_ITEM_FLOWERS };

int og_country_at(double x, double z);
void og_country_center(int country, double *x, double *z);
/* Block coordinate of the nearest capital center along one axis. */
int32_t og_city_origin(int32_t block);
double og_city_center_axis(double coordinate);
bool og_city_intersection(int32_t ix, int32_t iz);
void og_site(int country, int kind, OgSite *out);
bool og_site_near(double x, double z, double margin, OgSite *out);
const char *og_site_name(int kind);
#define OG_SITE_BOXES 12
/* Solid structures of a site, in world coordinates. */
int og_site_boxes(const OgSite *s, OgAABB out[OG_SITE_BOXES]);

uint64_t og_city_hash(uint64_t seed, int32_t x, int32_t z, uint64_t salt);
bool og_city_block(int32_t bx, int32_t bz);
bool og_city_park(uint64_t seed, int32_t bx, int32_t bz);
bool og_city_contains(double x, double z);
double og_city_local(double coordinate); /* offset within a block, 0..80 */
double og_city_road_offset(double coordinate); /* signed offset from nearest road center */
bool og_city_country_road(double x, double z);
bool og_city_building(uint64_t seed, int32_t bx, int32_t bz, int slot, OgBuilding *out);
bool og_city_business(const OgBuilding *b);
OgVec3 og_city_point(const OgBuilding *b, double u, double v);
void og_city_local_point(const OgBuilding *b, double x, double z, double *u, double *v);
float og_city_inward_yaw(const OgBuilding *b);
OgVec3 og_city_shopkeeper(const OgBuilding *b);
int og_city_building_boxes(const OgBuilding *b, OgAABB out[OG_CITY_BOXES]);
int og_city_props(uint64_t seed, int32_t bx, int32_t bz, OgCityProp out[OG_CITY_PROPS]);
bool og_city_prop_box(const OgCityProp *p, OgAABB *out);
bool og_city_inside(const OgBuilding *b, OgVec3 p);

/* Visit city collision boxes intersecting a query. */
typedef bool (*OgCityVisitor)(void *user, OgAABB box);
void og_city_visit(const OgWorld *w, OgAABB query, OgCityVisitor visit, void *user);

bool og_city_parked_car(uint64_t seed, int32_t bx, int32_t bz, int slot, OgCar *out);
bool og_city_car(const OgWorld *w, int32_t bx, int32_t bz, int slot, OgCar *out);
bool og_city_nearest_car(const OgWorld *w, OgVec3 p, double range, int member, OgCar *out);
bool og_car_blocked(const OgWorld *w, OgVec3 p, float yaw, int member);
void og_car_step(const OgWorld *w, OgDrive *d, double throttle, double steer, bool handbrake,
                 double dt, int member);
bool og_car_exit(const OgWorld *w, OgVec3 p, float yaw, OgVec3 *out);
OgVec3 og_city_safe_position(const OgWorld *w, OgVec3 p);

void og_life_init(OgLife *l);
bool og_life_valid(const OgLife *l);
void og_life_encode(OgWriter *w, const OgLife *l);
void og_life_decode(OgReader *r, OgLife *l);
bool og_life_equal(const OgLife *a, const OgLife *b);

const char *og_city_item_name(int item);
int og_city_item_price(int item);
int og_city_business_item(const OgBuilding *b, int choice);
const char *og_city_district(double x, double z);
#endif
