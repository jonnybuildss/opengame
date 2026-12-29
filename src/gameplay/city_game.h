#ifndef OG_CITY_GAME_H
#define OG_CITY_GAME_H
#include "og/client.h"
#include "og/city.h"

#define CITY_PEDESTRIANS 32
#define CITY_TRAFFIC 16
#define CITY_CHAR_VARIANTS 8
#define CITY_CHAR_FRAMES 8

typedef struct {
    OgVec3 position;
    float yaw, animation, speed;
    int32_t bx, bz;
    double along;
    int direction;
    uint8_t variant;
    bool active;
    double talk_until;
} CityPedestrian;

typedef struct {
    OgVec3 position;
    float yaw;
    double speed, cruise;
    int32_t ix, iz; /* intersection being approached */
    int direction;  /* 0 +z, 1 +x, 2 -z, 3 -x */
    uint8_t color;
    bool active;
    float waiting;  /* seconds behind the player at a green light */
} CityTraffic;

enum { CITY_TARGET_NONE, CITY_TARGET_CAR, CITY_TARGET_PED, CITY_TARGET_SHOP, CITY_TARGET_DELIVERY, CITY_TARGET_HOME, CITY_TARGET_SITE, CITY_TARGET_BUILD };

typedef struct {
    bool initialized;
    CityPedestrian pedestrians[CITY_PEDESTRIANS];
    CityTraffic traffic[CITY_TRAFFIC];
    uint32_t random;
    double time;
    float body_yaw;
    float animation;
    bool first_person;
    bool driving;
    double car_speed;
    float car_yaw;
    bool pending_vehicle;
    double pending_since;
    double collision_notice;
    double correction_time;
    bool returning;
    double return_time;
    bool preview_saved;
    OgMember preview_original;

    int target_type, target_index;
    OgCar target_car;
    OgBuilding target_building;
    char prompt[160];

    int dialogue_type, dialogue_index, dialogue_line;
    OgBuilding dialogue_building;
    char speaker[64];
    char dialogue[320];

    int phone_tab;
    bool waypoint;
    OgVec3 waypoint_pos;
    char waypoint_name[64];

    float hour_override;
    int weather_override;
    bool has_hour_override, has_weather_override;

    ClMesh cars[8];
    ClMesh characters[CITY_CHAR_VARIANTS][CITY_CHAR_FRAMES];
    ClMesh signals[3];
    bool meshes_ready;
} CityGame;

#endif
