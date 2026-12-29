#include "app.h"
#include "pad.h"
#include "../rendering/city_render.h"
#include "og/civ.h"

#define PI_C 3.14159265358979323846f

static const double DX[4] = {0, 1, 0, -1};
static const double DZ[4] = {1, 0, -1, 0};

static uint32_t rnd(CityGame *c) {
    c->random = c->random * 1664525u + 1013904223u;
    return c->random >> 8;
}
static double rndf(CityGame *c) { return (double)(rnd(c) & 65535) / 65536.0; }

static float angle_diff(float a, float b) {
    float d = remainderf(a - b, 2 * PI_C);
    return d;
}
static float approach_angle(float a, float b, float t) {
    return a + angle_diff(b, a) * OG_CLAMP(t, 0, 1);
}
static double dist2(OgVec3 a, OgVec3 b) { return hypot(a.x-b.x, a.z-b.z); }

OgMember *city_member(App *a) {
    OgWorld *w = a->session ? og_session_world(a->session) : NULL;
    if (!w) return NULL;
    const OgIdentity *id = og_session_identity(a->session);
    int i = og_world_member(w, id ? id->public_key : a->identity.public_key);
    return i >= 0 ? &w->members[i] : NULL;
}

static int member_index(App *a) {
    OgWorld *w = a->session ? og_session_world(a->session) : NULL;
    OgMember *m = city_member(a);
    return w && m ? (int)(m - w->members) : -1;
}

float city_hour(App *a) {
    if (a->city.hour_override >= 0 && a->city.has_hour_override) return a->city.hour_override;
    OgWorld *w = a->session ? og_session_world(a->session) : NULL;
    double seconds = w ? (double)w->tick / (double)OG_MAX(1, a->settings.tick_rate) : a->city.time;
    /* A full day lasts 48 minutes, beginning at 10:00. */
    return (float)fmod(10.0 + seconds / 120.0, 24.0);
}

/* 0 red, 1 amber, 2 green. */
static int signal_state(App *a, int axis) {
    double t = fmod(a->city.time, 18.0);
    if (axis == 0) return t < 7 ? 2 : t < 8.5 ? 1 : 0;
    return t >= 9 && t < 16 ? 2 : t >= 16 && t < 17.5 ? 1 : 0;
}

static void pedestrian_position(CityPedestrian *p) {
    const double lo = 12.1, hi = 67.9, side = hi-lo, perimeter = side*4;
    double s = fmod(p->along, perimeter);
    if (s < 0) s += perimeter;
    int edge = (int)(s/side);
    double f = s-edge*side;
    double x=0,z=0;
    switch (edge) {
    case 0: x=lo+f; z=lo; break;
    case 1: x=hi; z=lo+f; break;
    case 2: x=hi-f; z=hi; break;
    default: x=lo; z=hi-f; break;
    }
    static const int dirs[4] = {1,0,3,2};
    int d=dirs[edge];
    if (p->direction < 0) d=(d+2)%4;
    p->position=(OgVec3){p->bx*80.0+x,OG_CITY_GROUND+.04,p->bz*80.0+z};
    p->yaw=(float)atan2(DX[d],DZ[d]);
}

static void spawn_pedestrian(App *a, CityPedestrian *p, bool initial) {
    CityGame *c=&a->city;
    p->active=false;
    OgVec3 me=a->body.position;
    for (int tries=0;tries<16;tries++) {
        double angle=rndf(c)*2*PI_C;
        double radius=initial ? 5+rndf(c)*65 : 35+rndf(c)*55;
        double x=me.x+cos(angle)*radius, z=me.z+sin(angle)*radius;
        int32_t bx=(int32_t)floor(x/80), bz=(int32_t)floor(z/80);
        if (!og_city_block(bx,bz)) continue;
        p->bx=bx; p->bz=bz;
        p->along=rndf(c)*223.2;
        p->direction=(rnd(c)&1)?1:-1;
        p->speed=(float)(1.1+rndf(c)*.55);
        p->variant=(uint8_t)(1+rnd(c)%7);
        p->animation=(float)(rndf(c)*6);
        p->talk_until=0;
        pedestrian_position(p);
        if (dist2(p->position,me) > (initial?100:110)) continue;
        p->active=true;
        return;
    }
}

static void traffic_lane(CityTraffic *t, double *x, double *z) {
    int d=t->direction;
    double lane=1.85;
    /* Right-hand side of the direction of travel. */
    double rx=-DZ[d], rz=DX[d];
    *x=t->ix*80.0+rx*lane;
    *z=t->iz*80.0+rz*lane;
}

static void spawn_traffic(App *a, CityTraffic *t, bool initial) {
    CityGame *c=&a->city;
    t->active=false;
    OgVec3 me=a->body.position;
    for (int tries=0;tries<20;tries++) {
        int d=(int)(rnd(c)%4);
        int32_t bx=(int32_t)floor((me.x+(rndf(c)-.5)*150)/80.0+.5);
        int32_t bz=(int32_t)floor((me.z+(rndf(c)-.5)*150)/80.0+.5);
        if (!og_city_intersection(bx,bz)) continue;
        t->ix=bx; t->iz=bz; t->direction=d;
        double x,z;
        traffic_lane(t,&x,&z);
        double back=16+rndf(c)*48;
        t->position=(OgVec3){x-DX[d]*back,OG_CITY_GROUND,z-DZ[d]*back};
        if (!og_city_contains(t->position.x,t->position.z)) continue;
        double distance=dist2(t->position,me);
        if (distance<(initial?8:30) || distance>120) continue;
        bool overlap=false;
        for (int i=0;i<CITY_TRAFFIC;i++) {
            CityTraffic *o=&c->traffic[i];
            if (o!=t && o->active && dist2(o->position,t->position)<10) overlap=true;
        }
        if (overlap) continue;
        t->yaw=(float)atan2(DX[d],DZ[d]);
        t->cruise=7.5+rndf(c)*4.0;
        t->speed=t->cruise;
        t->color=(uint8_t)(rnd(c)%8);
        t->active=true;
        t->waiting=0;
        return;
    }
}

static bool intersection_valid(int32_t x,int32_t z) {
    return og_city_intersection(x,z);
}

static void update_traffic(App *a, CityTraffic *t, double dt) {
    CityGame *c=&a->city;
    int d=t->direction;
    double lx,lz;
    traffic_lane(t,&lx,&lz);
    /* Signed distance to the center line of the upcoming intersection. */
    double remaining=(lx-t->position.x)*DX[d]+(lz-t->position.z)*DZ[d];
    double desired=t->cruise;
    int axis=(d%2)==0?0:1;
    int sig=signal_state(a,axis);
    if (sig!=2 && remaining>12.5 && remaining<32) {
        double gap=remaining-14.5;
        desired=OG_MIN(desired,OG_MAX(0,gap*.9));
    }
    if (remaining<16 && remaining>-8) desired=OG_MIN(desired,7.0);

    for (int i=0;i<CITY_TRAFFIC;i++) {
        CityTraffic *o=&c->traffic[i];
        if (o==t || !o->active) continue;
        double ox=o->position.x-t->position.x, oz=o->position.z-t->position.z;
        double ahead=ox*DX[d]+oz*DZ[d];
        double lateral=fabs(-ox*DZ[d]+oz*DX[d]);
        if (ahead>0 && ahead<12 && lateral<2.2)
            desired=OG_MIN(desired,OG_MAX(0,(ahead-5.2)*1.3));
    }
    double px=a->body.position.x-t->position.x, pz=a->body.position.z-t->position.z;
    double ahead=px*DX[d]+pz*DZ[d];
    double lateral=fabs(-px*DZ[d]+pz*DX[d]);
    bool behind=ahead>0 && ahead<10 && lateral<(c->driving?2.4:1.5);
    if (behind) desired=OG_MIN(desired,OG_MAX(0,(ahead-(c->driving?5.0:3.0))*1.3));
    t->waiting=behind && sig==2 && t->speed<.5?t->waiting+(float)dt:0;

    for (int i=0;i<CITY_PEDESTRIANS;i++) {
        CityPedestrian *p=&c->pedestrians[i];
        if (!p->active) continue;
        double ox=p->position.x-t->position.x, oz=p->position.z-t->position.z;
        double f=ox*DX[d]+oz*DZ[d];
        if (f>0 && f<6 && fabs(-ox*DZ[d]+oz*DX[d])<1.5) desired=0;
    }

    double change=desired-t->speed;
    double rate=change>0?3.5:9.0;
    if (fabs(change)<=rate*dt) t->speed=desired;
    else t->speed+=change>0?rate*dt:-rate*dt;

    double step=t->speed*dt;
    t->position.x+=DX[d]*step;
    t->position.z+=DZ[d]*step;

    /* Decide on a turn before reaching the intersection, using a stable choice
     * derived from the intersection and the car's lane. */
    remaining-=step;
    if (remaining<=2.0) {
        uint32_t choice=rnd(c)%100;
        int next=d;
        if (choice<18) next=(d+1)%4;
        else if (choice<36) next=(d+3)%4;
        int32_t nx=t->ix+(int32_t)DX[next], nz=t->iz+(int32_t)DZ[next];
        if (!intersection_valid(nx,nz)) {
            next=d;
            nx=t->ix+(int32_t)DX[next]; nz=t->iz+(int32_t)DZ[next];
        }
        if (!intersection_valid(nx,nz)) {
            for (int k=1;k<4;k++) {
                int candidate=(d+k)%4;
                nx=t->ix+(int32_t)DX[candidate]; nz=t->iz+(int32_t)DZ[candidate];
                if (intersection_valid(nx,nz)) { next=candidate; break; }
            }
        }
        if (next!=d) {
            /* Continue to the new lane before turning on subsequent frames. */
            t->direction=next;
            /* The new lane may be slightly ahead or behind; retain position and
             * let lateral correction below align the car. */
        }
        t->ix+=(int32_t)DX[t->direction];
        t->iz+=(int32_t)DZ[t->direction];
        if (!intersection_valid(t->ix,t->iz)) { t->active=false; return; }
    }

    /* Align gradually with the current lane. */
    d=t->direction;
    traffic_lane(t,&lx,&lz);
    double blend=OG_MIN(1.0,dt*3.5);
    if (DX[d]==0) t->position.x+=(lx-t->position.x)*blend;
    else t->position.z+=(lz-t->position.z)*blend;
    float target=(float)atan2(DX[d],DZ[d]);
    t->yaw=approach_angle(t->yaw,target,(float)(dt*5.0));
}

static bool send_action(App *a, OgAction *act) {
    if (!a->session) return false;
    if (a->player_ready)
        og_session_move(a->session,a->body.position,a->city.driving?a->city.car_yaw:a->yaw,a->pitch);
    bool ok=og_session_action(a->session,act);
    if (!ok) {
        const char *s=og_session_status(a->session);
        app_notice(a,"%.180s",s&&*s?s:"That action is not available.");
        cl_audio_play(&a->audio,CL_SND_ERROR,.4f,0);
    }
    return ok;
}

static bool simple(App *a,uint8_t type,uint32_t amount) {
    OgAction act;
    memset(&act,0,sizeof(act));
    act.type=type; act.amount=amount;
    return send_action(a,&act);
}

static void sync_vehicle(App *a) {
    OgMember *m=city_member(a);
    if (!m) return;
    CityGame *c=&a->city;
    bool driving=m->life.driving!=0;
    if (driving!=c->driving) {
        OgVec3 p={m->x,m->y,m->z};
        og_body_init(&a->body,p);
        a->body.grounded=true;
        a->previous_position=p;
        c->driving=driving;
        c->car_speed=0;
        c->pending_vehicle=false;
        cl_audio_play(&a->audio,CL_SND_DOOR,.5f,0);
        if (driving) {
            c->car_yaw=m->yaw;
            a->yaw=m->yaw;
            a->pitch=-.12f;
        }
        c->body_yaw=m->yaw;
    }
}

static void set_waypoint(App *a,const OgBuilding *b) {
    a->city.waypoint=true;
    a->city.waypoint_pos=og_city_point(b,0,-1.5);
    og_copy(a->city.waypoint_name,sizeof(a->city.waypoint_name),b->name);
}

static void find_target(App *a) {
    CityGame *c=&a->city;
    c->target_type=CITY_TARGET_NONE;
    c->prompt[0]=0;
    OgWorld *w=a->session?og_session_world(a->session):NULL;
    OgMember *m=city_member(a);
    if (!w || !m || !a->player_ready) return;
    OgVec3 p=a->body.position;
    if (c->driving) {
        snprintf(c->prompt,sizeof(c->prompt),"F  Exit car");
        c->target_type=CITY_TARGET_CAR;
        return;
    }

    int32_t bx=(int32_t)floor(p.x/80),bz=(int32_t)floor(p.z/80);
    if (m->life.delivery) {
        OgBuilding b;
        if (og_city_building(w->seed,m->life.dest_x,m->life.dest_z,m->life.dest_slot,&b)) {
            OgVec3 door=og_city_point(&b,0,-1);
            if (og_city_inside(&b,p) || dist2(door,p)<3.8) {
                c->target_type=CITY_TARGET_DELIVERY;
                c->target_building=b;
                snprintf(c->prompt,sizeof(c->prompt),"E  Deliver package to %.60s  ($%u)",b.name,(unsigned)m->life.reward);
                return;
            }
        }
    }

    for (int s=0;s<4;s++) {
        OgBuilding b;
        if (!og_city_building(w->seed,bx,bz,s,&b) || !b.enterable || !og_city_inside(&b,p)) continue;
        if (og_city_business(&b)) {
            if (dist2(og_city_shopkeeper(&b),p)<4.2) {
                c->target_type=CITY_TARGET_SHOP;
                c->target_building=b;
                snprintf(c->prompt,sizeof(c->prompt),"E  Talk to shopkeeper");
                return;
            }
        } else if (b.type==OG_BLD_APARTMENT) {
            c->target_type=CITY_TARGET_HOME;
            c->target_building=b;
            snprintf(c->prompt,sizeof(c->prompt),"E  Rest in apartment lobby");
        }
    }

    OgSite site;
    if (c->target_type==CITY_TARGET_NONE && w->civ && w->civ->rng && og_site_near(p.x,p.z,10,&site)) {
        static const char *const use[OG_SITE_COUNT]={"Harvest crops","Mine resources","Manufacture goods",
                                                     "Play sports","Join military operations"};
        c->target_type=CITY_TARGET_SITE;
        c->target_index=site.kind;
        snprintf(c->prompt,sizeof(c->prompt),"E  %s",use[site.kind]);
    }

    if (c->target_type==CITY_TARGET_NONE && w->civ && w->civ->rng) {
        int me=member_index(a);
        for (int i=0;i<CIV_BUILDS;i++) {
            const CivBuild *b=&w->civ->builds[i];
            if (!b->active || b->owner!=me || hypot(b->x-p.x,b->z-p.z)>og_civ_build_half(b->kind)+5) continue;
            c->target_type=CITY_TARGET_BUILD;
            c->target_index=i;
            snprintf(c->prompt,sizeof(c->prompt),"E  Use your %s",og_civ_build(b->kind));
            break;
        }
    }

    double best=3.0;
    for (int i=0;i<CITY_PEDESTRIANS;i++) {
        CityPedestrian *ped=&c->pedestrians[i];
        if (!ped->active) continue;
        double d=dist2(ped->position,p);
        if (d<best && fabs(ped->position.y-p.y)<2) {
            best=d;
            c->target_type=CITY_TARGET_PED;
            c->target_index=i;
            snprintf(c->prompt,sizeof(c->prompt),"E  Talk to pedestrian");
        }
    }
    OgCar car;
    if (og_city_nearest_car(w,p,3.5,member_index(a),&car)) {
        c->target_car=car;
        if (c->target_type==CITY_TARGET_PED) {
            size_t n=strlen(c->prompt);
            snprintf(c->prompt+n,sizeof(c->prompt)-n,"     F  Drive car");
        } else {
            c->target_type=CITY_TARGET_CAR;
            snprintf(c->prompt,sizeof(c->prompt),"F  Drive car");
        }
    }
}

static const char *const ped_names[]={"Alex","Morgan","Sam","Jordan","Taylor","Casey","Riley","Jamie"};

static void open_dialogue(App *a) {
    CityGame *c=&a->city;
    OgMember *m=city_member(a);
    if (!m) return;
    if (c->target_type==CITY_TARGET_DELIVERY) {
        uint16_t reward=m->life.reward;
        if (simple(a,OG_ACT_COMPLETE_DELIVERY,0)) {
            app_notice(a,"Delivery handed over. Reward: $%u.",(unsigned)reward);
            c->waypoint=false;
            cl_audio_play(&a->audio,CL_SND_COLLECT,.6f,0);
        }
        return;
    }
    if (c->target_type==CITY_TARGET_BUILD) {
        OgWorld *w=og_session_world(a->session);
        int kind=w->civ->builds[c->target_index].kind;
        if (kind==1 || kind==3) {
            if (civ_send(a,CIV_OP_GATHER,0,0,0)) app_notice(a,"You gathered resources.");
        } else if (kind==2) {
            if (civ_send(a,CIV_OP_CHOP,0,0,0)) app_notice(a,"You cut timber.");
        } else if (kind==5) civ_open(a,P_CRAFT);
        else if (kind==6) {
            if (civ_send(a,CIV_OP_HEAL,0,0,0)) app_notice(a,"You were treated at your clinic.");
        } else if (kind==0) {
            if (civ_send(a,CIV_OP_CABIN_REST,0,0,0)) app_notice(a,"You rested in your cabin.");
        } else civ_open(a,P_BUILD);
        return;
    }
    if (c->target_type==CITY_TARGET_SITE) {
        switch (c->target_index) {
        case OG_SITE_FARM: case OG_SITE_MINE:
            if (civ_send(a,CIV_OP_GATHER,0,0,0)) {
                app_notice(a,c->target_index==OG_SITE_FARM?"You harvested food.":"You mined resources.");
                cl_audio_play(&a->audio,CL_SND_COLLECT,.5f,0);
            }
            break;
        case OG_SITE_FACTORY: civ_open(a,P_CRAFT); break;
        case OG_SITE_STADIUM: civ_open(a,P_SPORTS); break;
        default: civ_open(a,P_WAR); break;
        }
        return;
    }
    if (c->target_type==CITY_TARGET_HOME) {
        if (simple(a,OG_ACT_REST,0)) app_notice(a,"You rested in the lobby and recovered your energy.");
        return;
    }
    if (c->target_type==CITY_TARGET_SHOP) {
        c->dialogue_type=CITY_TARGET_SHOP;
        c->dialogue_building=c->target_building;
        snprintf(c->speaker,sizeof(c->speaker),"%.60s",c->target_building.name);
        const char *greeting="Welcome in. Take a look around.";
        if (c->target_building.type==OG_BLD_CAFE) greeting="Good to see you! Would you like a fresh coffee?";
        if (c->target_building.type==OG_BLD_RESTAURANT) greeting="Welcome! The kitchen is serving today's special.";
        if (c->target_building.type==OG_BLD_SHOP) greeting="Hello! We have groceries and fresh flowers today.";
        og_copy(c->dialogue,sizeof(c->dialogue),greeting);
        c->dialogue_line=0;
        app_screen(a,SCR_DIALOGUE);
        return;
    }
    if (c->target_type==CITY_TARGET_PED) {
        CityPedestrian *p=&c->pedestrians[c->target_index];
        c->dialogue_type=CITY_TARGET_PED;
        c->dialogue_index=c->target_index;
        c->dialogue_line=0;
        snprintf(c->speaker,sizeof(c->speaker),"%s",ped_names[p->variant%8]);
        static const char *const lines[]={
            "Hello! It's a nice day for a walk around the city.",
            "If you're looking for work, local businesses always need couriers.",
            "I usually stop by the cafe for coffee before heading to the office.",
            "The park is a good place to take a break. You'll find it on your map.",
            "There are cars parked along the street if you need to get across town."
        };
        og_copy(c->dialogue,sizeof(c->dialogue),lines[rnd(c)%5]);
        OgWorld *w=og_session_world(a->session);
        if (w && w->civ && w->civ->rng) {
            int country=og_country_at(p->position.x,p->position.z);
            CivCountry *n=&w->civ->countries[country];
            CivPlayer *me=&w->civ->players[member_index(a)];
            char first[16],last[16];
            int id=(int)(p->bx*31+p->bz*17+c->dialogue_index*7);
            og_civ_word(w->seed,country,id,first,sizeof(first));
            og_civ_word(w->seed,country,id+1000,last,sizeof(last));
            first[0]=(char)(first[0]-32); last[0]=(char)(last[0]-32);
            snprintf(c->speaker,sizeof(c->speaker),"%s %s",first,last);
            if (me->languages[country]<40) {
                char phrase[80];
                og_civ_phrase(w,country,c->dialogue_index,phrase,sizeof(phrase));
                snprintf(c->dialogue,sizeof(c->dialogue),"%s (They are speaking %s. Learn the language to understand them.)",
                         phrase,n->language);
            } else if (n->festival) {
                snprintf(c->dialogue,sizeof(c->dialogue),"Welcome to the %s festival! Come and celebrate with us.",n->capital);
            } else if (w->civ->news_count && (rnd(c)&1)) {
                snprintf(c->dialogue,sizeof(c->dialogue),"Did you hear the news? %s",w->civ->news[0].text);
            }
        }
        p->talk_until=c->time+30;
        p->yaw=(float)atan2(a->body.position.x-p->position.x,a->body.position.z-p->position.z);
        c->body_yaw=(float)atan2(p->position.x-a->body.position.x,p->position.z-a->body.position.z);
        app_screen(a,SCR_DIALOGUE);
    }
}

static void toggle_car(App *a) {
    CityGame *c=&a->city;
    if (c->pending_vehicle) return;
    find_target(a);
    if (c->driving) {
        if (fabs(c->car_speed)>3.0) {
            app_notice(a,"Slow down before getting out of the car.");
            return;
        }
        if (simple(a,OG_ACT_EXIT_CAR,0)) c->pending_vehicle=true;
    } else {
        OgWorld *w=og_session_world(a->session);
        OgCar car;
        if (!w || !og_city_nearest_car(w,a->body.position,3.5,member_index(a),&car)) {
            app_notice(a,"Move closer to a parked car to drive.");
            return;
        }
        OgAction act;
        memset(&act,0,sizeof(act));
        act.type=OG_ACT_ENTER_CAR;
        act.x=car.bx; act.z=car.bz; act.y=car.slot;
        if (send_action(a,&act)) c->pending_vehicle=true;
    }
    c->pending_since=c->time;
    sync_vehicle(a);
}

void city_free(App *a) {
    CityGame *c=&a->city;
    for (int i=0;i<8;i++) cl_mesh_free(&c->cars[i]);
    for (int i=0;i<CITY_CHAR_VARIANTS;i++)
        for (int j=0;j<CITY_CHAR_FRAMES;j++) cl_mesh_free(&c->characters[i][j]);
    for (int i=0;i<3;i++) cl_mesh_free(&c->signals[i]);
    c->meshes_ready=false;
    civ_free(a);
}

void city_reset(App *a) {
    CityGame *c=&a->city;
    /* Preserve allocated rendering caches across worlds. */
    c->initialized=false;
    c->driving=false;
    c->car_speed=0;
    c->pending_vehicle=false;
    c->returning=false;
    c->correction_time=0;
    c->waypoint=false;
    c->target_type=CITY_TARGET_NONE;
    c->animation=0;
    memset(c->pedestrians,0,sizeof(c->pedestrians));
    memset(c->traffic,0,sizeof(c->traffic));
    a->civ.travel_to=0;
    a->civ.activity=0;
    a->civ.soccer=false;
    a->civ.battle=false;
    a->civ.pet_placed=false;
    a->civ.police_active=false;
    a->civ.seen_news[0]=0;
    a->civ.seen_country=0;
    a->civ.page=0;
    a->civ.world_map=false;
}

void city_start(App *a) {
    CityGame *c=&a->city;
    OgWorld *w=og_session_world(a->session);
    OgMember *m=city_member(a);
    if (!w || !m) return;
    c->random=(uint32_t)(w->seed^(w->seed>>32)^0x9e3779b9u);
    c->time=0;
    c->body_yaw=a->yaw;
    c->driving=m->life.driving!=0;
    c->car_yaw=m->yaw;
    c->car_speed=0;
    c->initialized=true;
    for (int i=0;i<CITY_PEDESTRIANS;i++) spawn_pedestrian(a,&c->pedestrians[i],true);
    for (int i=0;i<CITY_TRAFFIC;i++) spawn_traffic(a,&c->traffic[i],true);
    if (m->life.delivery) {
        OgBuilding b;
        if (og_city_building(w->seed,m->life.dest_x,m->life.dest_z,m->life.dest_slot,&b))
            set_waypoint(a,&b);
    }
    find_target(a);
}

void city_tick(App *a,double dt) {
    CityGame *c=&a->city;
    OgWorld *w=a->session?og_session_world(a->session):NULL;
    if (!w || !a->player_ready) return;
    if (!c->initialized) city_start(a);
    civ_tick(a,dt);
    sync_vehicle(a);
    c->time+=dt;
    if (c->pending_vehicle && c->time-c->pending_since>3) c->pending_vehicle=false;

    if (c->driving) {
        double throttle=0,steer=0;
        bool brake=false;
        if (a->screen==SCR_PLAY && (a->ui.in.focused || !a->window)) {
            throttle=(a->ui.in.down[a->settings.keys[CL_ACT_FORWARD]]?1:0)-
                     (a->ui.in.down[a->settings.keys[CL_ACT_BACK]]?1:0);
            steer=(a->ui.in.down[a->settings.keys[CL_ACT_RIGHT]]?1:0)-
                  (a->ui.in.down[a->settings.keys[CL_ACT_LEFT]]?1:0);
            brake=a->ui.in.down[a->settings.keys[CL_ACT_JUMP]];
            if (throttle==0) throttle=a->pad.gas-a->pad.brake;
            if (steer==0) steer=a->pad.steer;
        } else if (a->screen!=SCR_PLAY) {
            /* Stop the car while a menu is open. */
            brake=true;
        }
        OgDrive d={a->body.position,c->car_yaw,c->car_speed,false};
        og_car_step(w,&d,throttle,steer,brake,dt,member_index(a));

        /* Ambient traffic is local; prevent driving through nearby traffic cars. */
        for (int i=0;i<CITY_TRAFFIC;i++) {
            CityTraffic *t=&c->traffic[i];
            if (!t->active) continue;
            double after=dist2(d.position,t->position);
            double before=dist2(a->body.position,t->position);
            if (after<2.6 && after<before) {
                d.position=a->body.position;
                d.yaw=c->car_yaw;
                d.speed=0;
                d.collided=true;
                break;
            }
        }
        a->body.position=d.position;
        a->body.velocity=(OgVec3){sin(d.yaw)*d.speed,0,cos(d.yaw)*d.speed};
        a->body.grounded=true;
        double impact=fabs(c->car_speed-d.speed);
        c->car_speed=d.speed;
        c->car_yaw=d.yaw;
        c->body_yaw=d.yaw;
        if (d.collided && c->time>c->collision_notice) {
            cl_audio_play(&a->audio,CL_SND_CRASH,(float)OG_CLAMP(impact/14,.12,1),0);
            c->collision_notice=c->time+.6;
            app_bump(a,.8f,.25f);
        }
        if (fabs(c->car_speed)>2 && a->screen==SCR_PLAY) {
            float target=c->car_yaw;
            a->yaw=approach_angle(a->yaw,target,(float)(dt*2.2));
        }
    } else {
        double dx=a->body.position.x-a->previous_position.x;
        double dz=a->body.position.z-a->previous_position.z;
        double moved=hypot(dx,dz);
        if (moved>.0005 && moved<3) {
            c->body_yaw=approach_angle(c->body_yaw,(float)atan2(dx,dz),(float)(dt*12));
            c->animation+=(float)(moved*4.2);
        } else {
            c->animation=approach_angle(c->animation,0,(float)(dt*10));
        }
    }

    for (int i=0;i<CITY_PEDESTRIANS;i++) {
        CityPedestrian *p=&c->pedestrians[i];
        if (!p->active || dist2(p->position,a->body.position)>125) {
            if (dt>0) spawn_pedestrian(a,p,false);
            continue;
        }
        if (a->screen==SCR_DIALOGUE && c->dialogue_type==CITY_TARGET_PED && c->dialogue_index==i) continue;
        if (p->talk_until>c->time) p->talk_until=0;
        double next=p->along+p->direction*p->speed*dt;
        CityPedestrian candidate=*p;
        candidate.along=next;
        pedestrian_position(&candidate);
        /* Give the player room rather than walking through them. */
        if (dist2(candidate.position,a->body.position)<.65 &&
            dist2(candidate.position,a->body.position)<dist2(p->position,a->body.position)) {
            p->direction=-p->direction;
            continue;
        }
        p->along=next;
        pedestrian_position(p);
        p->animation+=(float)(dt*p->speed*4.2);
    }
    for (int i=0;i<CITY_TRAFFIC;i++) {
        CityTraffic *t=&c->traffic[i];
        if (!t->active || dist2(t->position,a->body.position)>140) {
            if (dt>0) spawn_traffic(a,t,false);
            continue;
        }
        update_traffic(a,t,dt);
    }
    find_target(a);
}

void city_camera(App *a,OgVec3 feet,ClCamera *cam) {
    CityGame *c=&a->city;
    OgWorld *w=og_session_world(a->session);
    cam->yaw=a->yaw; cam->pitch=a->pitch;
    cam->fov=(float)a->settings.fov;
    if (c->first_person) {
        cam->position=feet;
        cam->position.y+=c->driving?1.25:1.6;
        if (a->settings.head_bob && a->body.grounded && !c->driving) {
            double vx=a->body.velocity.x,vz=a->body.velocity.z;
            if (vx*vx+vz*vz>.1)
                cam->position.y+=sin(a->step_distance/1.8*3.141592653589793)*.025;
        }
        return;
    }
    OgVec3 target=feet;
    target.y+=c->driving?1.65:1.55;
    float pitch=OG_CLAMP(a->pitch,-1.15f,.85f);
    cam->pitch=pitch;
    OgVec3 f=cl_direction(cam->yaw,pitch);
    double distance=c->driving?6.8:4.0;
    double shoulder=c->driving?0:.48;
    double rx=-cos(cam->yaw),rz=sin(cam->yaw);
    OgVec3 desired={
        target.x-f.x*distance+rx*shoulder,
        target.y-f.y*distance,
        target.z-f.z*distance+rz*shoulder
    };
    if (w) {
        OgVec3 dir={desired.x-target.x,desired.y-target.y,desired.z-target.z};
        double len=sqrt(dir.x*dir.x+dir.y*dir.y+dir.z*dir.z);
        OgHit hit=og_world_raycast(w,target,dir,len+.2);
        if (hit.hit) {
            double allowed=OG_MAX(.15,hit.distance-.25);
            if (allowed<len) {
                desired=(OgVec3){target.x+dir.x/len*allowed,target.y+dir.y/len*allowed,
                                 target.z+dir.z/len*allowed};
            }
        }
        double ground=og_world_height(w,desired.x,desired.z)+.25;
        if (desired.y<ground) desired.y=ground;
    }
    cam->position=desired;
}

static void cache_meshes(CityGame *c) {
    if (c->meshes_ready) return;
    for (int i=0;i<8;i++) cl_build_car(&c->cars[i],(unsigned)i);
    for (int i=0;i<CITY_CHAR_VARIANTS;i++)
        for (int j=0;j<CITY_CHAR_FRAMES;j++)
            cl_build_character(&c->characters[i][j],(uint32_t)i,2*PI_C*(float)j/CITY_CHAR_FRAMES);
    static const uint8_t mats[3]={CL_SIGNAL_RED,CL_SIGNAL_AMBER,CL_SIGNAL_GREEN};
    for (int s=0;s<3;s++) {
        ClMesh *m=&c->signals[s];
        float y=4.12f-(float)s*.32f;
        /* Four faces, so the active lamp is visible from each approach. */
        cl_mesh_box(m,-.12f,y-.12f,-.27f,.12f,y+.12f,.27f,mats[s],128,63);
        cl_mesh_box(m,-.27f,y-.12f,-.12f,.27f,y+.12f,.12f,mats[s],128,63);
        for (uint32_t k=0;k<m->tri_count;k++) m->tris[k].flags|=CL_TRI_EMISSIVE;
        cl_mesh_shrink(m);
    }
    c->meshes_ready=true;
}

static void draw_character(App *a,unsigned variant,float animation,OgVec3 p,float yaw) {
    int frame=(int)floorf(fmodf(fabsf(animation),2*PI_C)/(2*PI_C)*CITY_CHAR_FRAMES);
    frame=OG_CLAMP(frame,0,CITY_CHAR_FRAMES-1);
    cl_renderer_mesh(&a->renderer,&a->city.characters[variant%CITY_CHAR_VARIANTS][frame],
                     p,yaw,&a->assets.materials,false);
}

void city_render_entities(App *a,OgVec3 feet) {
    CityGame *c=&a->city;
    OgWorld *w=a->session?og_session_world(a->session):NULL;
    if (!w) return;
    if (!c->initialized) city_start(a);
    cache_meshes(c);
    ClRenderer *r=&a->renderer;
    double range=(double)a->settings.render_distance*16+8;
    int me=member_index(a);

    if (!c->driving && !c->first_person) {
        OgVec3 p=feet;
        if (og_city_contains(p.x,p.z) && fabs(og_city_road_offset(p.x))>=10 &&
            fabs(og_city_road_offset(p.z))>=10 && fabs(p.y-OG_CITY_GROUND)<.1) p.y+=.04;
        static const unsigned outfits[5]={0,2,3,6,7};
        unsigned look=0;
        if (w->civ && w->civ->rng && me>=0) look=outfits[OG_MIN(w->civ->players[me].outfit,4)];
        draw_character(a,look,c->animation,p,c->body_yaw);
    }
    ClEntities *e=&a->entities;
    for (uint32_t i=0;i<e->count;i++) {
        if (!(e->mask[i]&CL_COMP_CHARACTER)) continue;
        if (dist2(e->position[i],feet)>range) continue;
        int idx=og_world_member(w,e->owner[i]);
        if (idx>=0 && w->members[idx].life.driving) {
            const OgLife *l=&w->members[idx].life;
            OgCar car;
            unsigned color=0;
            if (og_city_parked_car(w->seed,l->car_x,l->car_z,l->car_slot,&car)) color=car.color;
            cl_renderer_mesh(r,&c->cars[color%8],e->position[i],e->yaw[i],&a->assets.materials,false);
        } else {
            static const unsigned outfits[5]={0,2,3,6,7};
            unsigned look=(unsigned)(e->id[i]%8);
            if (idx>=0 && w->civ && w->civ->rng && w->civ->players[idx].outfit)
                look=outfits[OG_MIN(w->civ->players[idx].outfit,4)];
            draw_character(a,look,e->animation[i],e->position[i],e->yaw[i]);
        }
    }

    int32_t bx=(int32_t)floor(feet.x/80),bz=(int32_t)floor(feet.z/80);
    for (int dz=-2;dz<=2;dz++) for (int dx=-2;dx<=2;dx++) {
        for (int s=0;s<4;s++) {
            OgCar car;
            if (!og_city_car(w,bx+dx,bz+dz,s,&car)) continue;
            if (car.owner>=0 && w->civ && w->civ->rng && w->civ->players[car.owner].car_model)
                car.color=(uint8_t)(w->civ->players[car.owner].car_model*2%8);
            if (car.driving) {
                if (car.owner==me)
                    cl_renderer_mesh(r,&c->cars[car.color%8],feet,c->car_yaw,&a->assets.materials,false);
                continue;
            }
            if (dist2(car.position,feet)>range) continue;
            cl_renderer_mesh(r,&c->cars[car.color%8],car.position,car.yaw,&a->assets.materials,false);
        }
        if (og_city_block(bx+dx,bz+dz)) {
            for (int s=0;s<4;s++) {
                OgBuilding b;
                if (!og_city_building(w->seed,bx+dx,bz+dz,s,&b) || !og_city_business(&b)) continue;
                OgVec3 k=og_city_shopkeeper(&b);
                if (dist2(k,feet)<65)
                    draw_character(a,(unsigned)(2+(b.hash%6)),0,k,og_city_inward_yaw(&b)+PI_C);
            }
            OgCityProp props[OG_CITY_PROPS];
            int n=og_city_props(w->seed,bx+dx,bz+dz,props);
            for (int i=0;i<n;i++) if (props[i].type==OG_PROP_SIGNAL) {
                OgVec3 p={props[i].x,OG_CITY_GROUND,props[i].z};
                if (dist2(p,feet)>range) continue;
                int state=signal_state(a,props[i].variant&1);
                int lamp=state==2?2:state==1?1:0;
                cl_renderer_mesh(r,&c->signals[lamp],p,0,&a->assets.materials,false);
            }
        }
    }
    /* Player-owned cars can be outside the original parking block. */
    for (int i=0;i<w->member_count;i++) {
        const OgLife *l=&w->members[i].life;
        if (!l->has_car) continue;
        if (abs(l->car_x-bx)<=2 && abs(l->car_z-bz)<=2) continue;
        OgCar car;
        if (!og_city_car(w,l->car_x,l->car_z,l->car_slot,&car)) continue;
        if (w->civ && w->civ->rng && w->civ->players[i].car_model)
            car.color=(uint8_t)(w->civ->players[i].car_model*2%8);
        if (car.driving) {
            if (i==me) cl_renderer_mesh(r,&c->cars[car.color%8],feet,c->car_yaw,&a->assets.materials,false);
        } else if (dist2(car.position,feet)<=range)
            cl_renderer_mesh(r,&c->cars[car.color%8],car.position,car.yaw,&a->assets.materials,false);
    }

    for (int i=0;i<CITY_PEDESTRIANS;i++) {
        CityPedestrian *p=&c->pedestrians[i];
        if (p->active && dist2(p->position,feet)<range)
            draw_character(a,p->variant,p->animation,p->position,p->yaw);
    }
    for (int i=0;i<CITY_TRAFFIC;i++) {
        CityTraffic *t=&c->traffic[i];
        if (t->active && dist2(t->position,feet)<range)
            cl_renderer_mesh(r,&c->cars[t->color%8],t->position,t->yaw,&a->assets.materials,false);
    }
    civ_render(a,feet);
}

/* ---------- City interface ---------- */

static void centered(AppUI *u,int x,int y,const char *text,uint32_t color,float size) {
    ui_text(u,x-ui_text_width(u,text,size)/2,y,text,color,size);
}

static uint32_t map_color(const OgWorld *w,double x,double z) {
    if (!og_city_contains(x,z)) {
        if (og_city_country_road(x,z)) return 0x777d82;
        OgSite site;
        if (og_site_near(x,z,0,&site)) {
            static const uint32_t colors[OG_SITE_COUNT]={0xa89a4a,0x7a6a5a,0x8a6a60,0x3f8f4f,0x6a6f5a};
            return colors[site.kind];
        }
        static const uint32_t land[OG_COUNTRIES]={0x526f4b,0xc8d0d8,0x4f7a5a,0xc2a86a,0x3d5e3a,
                                                  0x526f4b,0x4f7a5a,0x6a7058,0xc2a86a};
        int country=og_country_at(x,z);
        if ((country==2 || country==6) && og_base_height(w->seed,(int32_t)floor(x),(int32_t)floor(z))<0) return 0x3a6a9a;
        return land[country];
    }
    double rx=fabs(og_city_road_offset(x)),rz=fabs(og_city_road_offset(z));
    if (rx<10 || rz<10) return 0x8b9298;
    if (rx<14 || rz<14) return 0xb5b7b2;
    int32_t bx=(int32_t)floor(x/80),bz=(int32_t)floor(z/80);
    if (!og_city_block(bx,bz)) return 0xb5b7b2;
    if (og_city_park(w->seed,bx,bz)) return 0x5f9b61;
    double lx=og_city_local(x),lz=og_city_local(z);
    int slot=(lx>=40?1:0)+(lz>=40?2:0);
    OgBuilding b;
    if (og_city_building(w->seed,bx,bz,slot,&b)) {
        OgVec3 p={x,OG_CITY_GROUND,z};
        if (og_city_inside(&b,p)) {
            switch (b.type) {
            case OG_BLD_OFFICE: return 0x426b89;
            case OG_BLD_APARTMENT: return 0x59606b;
            case OG_BLD_CAFE: return 0xc58b50;
            case OG_BLD_RESTAURANT: return 0xb7655b;
            default: return 0x5e9187;
            }
        }
    }
    return 0x3d4650;
}

static void marker(AppUI *u,int x,int y,int size,uint32_t color) {
    ui_rect(u,x-size-1,y-size-1,size*2+3,size*2+3,0x101820,256);
    ui_rect(u,x-size,y-size,size*2+1,size*2+1,color,256);
}

bool city_destination(App *a,OgVec3 *out,char *name,size_t cap) {
    if (a->civ.activity) {
        static const char *const names[]={"Taxi destination","Race checkpoint","","Patrol point","Rush drop-off","Freight destination"};
        *out=a->civ.activity_goal;
        if (name) og_copy(name,cap,names[a->civ.activity-1]);
        return true;
    }
    OgWorld *w=og_session_world(a->session);
    OgMember *m=city_member(a);
    if (w && m && m->life.delivery) {
        OgBuilding b;
        if (og_city_building(w->seed,m->life.dest_x,m->life.dest_z,m->life.dest_slot,&b)) {
            *out=og_city_point(&b,0,-1);
            if (name) snprintf(name,cap,"%.60s",b.name);
            return true;
        }
    }
    if (a->city.waypoint) {
        *out=a->city.waypoint_pos;
        if (name) snprintf(name,cap,"%.60s",a->city.waypoint_name);
        return true;
    }
    return false;
}

static void draw_minimap(App *a,int x,int y,int size) {
    AppUI *u=&a->ui;
    OgWorld *w=og_session_world(a->session);
    if (!w) return;
    ui_rect(u,x-3,y-3,size+6,size+6,0x101820,240);
    const int cell=3;
    double meters=150.0;
    double scale=meters/size;
    double fx=sin(a->yaw),fz=cos(a->yaw);
    double rx=-cos(a->yaw),rz=sin(a->yaw);
    OgVec3 p=a->body.position;
    for (int j=0;j<size;j+=cell) {
        for (int i=0;i<size;i+=cell) {
            double right=(i+cell*.5-size*.5)*scale;
            double forward=(size*.5-j-cell*.5)*scale;
            double wx=p.x+rx*right+fx*forward;
            double wz=p.z+rz*right+fz*forward;
            ui_rect(u,x+i,y+j,OG_MIN(cell,size-i),OG_MIN(cell,size-j),map_color(w,wx,wz),256);
        }
    }
    OgVec3 dest;
    bool has=city_destination(a,&dest,NULL,0);
    if (has) {
        double dx=dest.x-p.x,dz=dest.z-p.z;
        double mx=(dx*rx+dz*rz)/scale, my=-(dx*fx+dz*fz)/scale;
        double limit=size*.5-6;
        double largest=OG_MAX(fabs(mx),fabs(my));
        if (largest>limit) { mx*=limit/largest; my*=limit/largest; }
        marker(u,x+size/2+(int)mx,y+size/2+(int)my,4,0xffd34f);
    }
    for (int i=0;i<CITY_TRAFFIC;i++) {
        CityTraffic *t=&a->city.traffic[i];
        if (!t->active) continue;
        double dx=t->position.x-p.x,dz=t->position.z-p.z;
        int mx=(int)((dx*rx+dz*rz)/scale),my=(int)(-(dx*fx+dz*fz)/scale);
        if (abs(mx)<size/2-3 && abs(my)<size/2-3)
            ui_rect(u,x+size/2+mx-1,y+size/2+my-1,3,3,0xe8e8e8,256);
    }
    int cx=x+size/2,cy=y+size/2;
    if (w->civ && w->civ->rng) {
        for (int i=0;i<CIV_BUILDS;i++) {
            const CivBuild *b=&w->civ->builds[i];
            if (!b->active) continue;
            double dx=b->x-p.x,dz=b->z-p.z;
            int mx=(int)((dx*rx+dz*rz)/scale),my=(int)(-(dx*fx+dz*fz)/scale);
            if (abs(mx)<size/2-3 && abs(my)<size/2-3) ui_rect(u,cx+mx-2,cy+my-2,5,5,0xff9f40,256);
        }
    }
    ui_rect(u,cx-4,cy-4,9,9,0x101820,256);
    ui_rect(u,cx-2,cy-3,5,6,0x45c8ff,256);
    ui_rect(u,cx-1,cy-6,3,4,0xffffff,256);

    double nx=fz,ny=fx; /* north is +z: right component = rz, up = fz */
    (void)nx; (void)ny;
    double north_right=rz;
    double north_up=fz;
    int tx=cx+(int)(north_right*(size/2-10));
    int ty=cy-(int)(north_up*(size/2-10));
    centered(u,tx,ty-4,"N",0xffffff,1.25f);
}

/* Respect custom bindings but ignore the unused legacy actions hidden in Controls. */
bool app_shortcut_available(const App *a,int key) {
    for (int i=0;i<CL_ACT_COUNT;i++) {
        if (i==CL_ACT_PLACE || i==CL_ACT_PREVIOUS || i==CL_ACT_NEXT || i==CL_ACT_PICK) continue;
        if (a->settings.keys[i]==key) return false;
    }
    return true;
}

void city_hud(App *a) {
    AppUI *u=&a->ui;
    CityGame *c=&a->city;
    int vw=(int)((float)a->renderer.width/u->scale);
    int vh=(int)((float)a->renderer.height/u->scale);
    OgWorld *w=a->session?og_session_world(a->session):NULL;
    OgMember *m=city_member(a);
    char buf[256];
    if (!w || !m) return;

    ClEntities *e=&a->entities;
    for (uint32_t i=0;i<e->count;i++) {
        if (!(e->mask[i]&CL_COMP_CHARACTER)) continue;
        OgVec3 p=e->position[i]; p.y+=2.05;
        float x,y;
        if (cl_renderer_project(&a->renderer,p,&x,&y)) {
            int tx=(int)(x/u->scale),ty=(int)(y/u->scale);
            int tw=ui_text_width(u,e->name[i],1.5f);
            ui_round(u,tx-tw/2-4,ty-3,tw+8,17,6,0x101820,170);
            ui_text(u,tx-tw/2,ty,e->name[i],0xffffff,1.5f);
        }
    }

    float hour=city_hour(a);
    int hh=(int)hour,mm=(int)((hour-(float)hh)*60);
    const char *place=og_city_district(a->body.position.x,a->body.position.z);
    int32_t bx=(int32_t)floor(a->body.position.x/80),bz=(int32_t)floor(a->body.position.z/80);
    for (int s=0;s<4;s++) {
        OgBuilding b;
        if (og_city_building(w->seed,bx,bz,s,&b) && b.enterable && og_city_inside(&b,a->body.position))
            place=b.name;
    }
    if (!a->settings.diagnostics) {
        ui_round(u,12,12,250,52,6,0x111b26,210);
        ui_text(u,24,21,place,0xffffff,1.75f);
        snprintf(buf,sizeof(buf),"%02d:%02d   %s",hh,mm,c->driving?"Driving":"On foot");
        ui_text(u,24,44,buf,0xb9c8d6,1.25f);
    }

    int right=vw-190;
    ui_round(u,right,12,178,52,6,0x111b26,210);
    snprintf(buf,sizeof(buf),"$%u",(unsigned)m->life.cash);
    ui_text(u,right+12,21,buf,0x8de3a5,2);
    snprintf(buf,sizeof(buf),"Energy %u%%",(unsigned)m->life.energy);
    ui_text(u,right+12,45,buf,0xdce5ed,1.25f);

    int map=OG_MIN(174,OG_MAX(110,vh/4));
    draw_minimap(a,15,vh-map-15,map);

    if (c->driving) {
        int x=vw-172,y=vh-100;
        ui_round(u,x,y,157,85,6,0x111b26,220);
        snprintf(buf,sizeof(buf),"%.0f",fabs(c->car_speed)*3.6);
        ui_text(u,x+14,y+12,buf,0xffffff,4);
        ui_text(u,x+105,y+27,"km/h",0xb9c8d6,1.25f);
        const char *gear=c->car_speed<-.2?"R":c->car_speed>.2?"D":"N";
        snprintf(buf,sizeof(buf),"%s   %s: handbrake",gear,
                 a->pad.active?cl_pad_button(a->pad.kind,OG_PAD_SOUTH):"Space");
        ui_text(u,x+14,y+61,buf,0xb9c8d6,1.1f);
        city_radio_hud(a,x+157,y-8);
    }

    OgVec3 dest; char name[80];
    if (city_destination(a,&dest,name,sizeof(name))) {
        double d=dist2(dest,a->body.position);
        if (m->life.delivery && !a->civ.activity)
            snprintf(buf,sizeof(buf),"Delivery: %.60s  |  %.0f m  |  $%u",name,d,(unsigned)m->life.reward);
        else snprintf(buf,sizeof(buf),"%.60s  |  %.0f m",name,d);
        int tw=ui_text_width(u,buf,1.4f);
        int y=a->notice[0]&&a->now<a->notice_until?72:38;
        if (vw<1000) y=72;
        ui_round(u,vw/2-tw/2-12,y,tw+24,28,6,0x111b26,220);
        centered(u,vw/2,y+8,buf,0xffd96b,1.4f);

        float sx,sy;
        OgVec3 marker_pos=dest; marker_pos.y+=2.5;
        if (cl_renderer_project(&a->renderer,marker_pos,&sx,&sy)) {
            int x=(int)(sx/u->scale), yy=(int)(sy/u->scale);
            marker(u,x,yy,5,0xffd34f);
            snprintf(buf,sizeof(buf),"%.0f m",d);
            centered(u,x,yy+10,buf,0xffffff,1.25f);
        }
    }

    if (c->prompt[0]) {
        char shown[sizeof(c->prompt)+32];
        const char *prompt=cl_pad_hint(&a->pad,c->prompt,shown,sizeof(shown));
        int tw=ui_text_width(u,prompt,1.5f);
        int y=vh-65;
        ui_round(u,vw/2-tw/2-12,y,tw+24,30,6,0x111b26,220);
        centered(u,vw/2,y+9,prompt,0xffffff,1.5f);
    }

    char keys[160],pad_hint[224];
    const char *hint=keys;
    snprintf(keys,sizeof(keys),"%s   V Camera   M Map   Tab Phone%s%s%s",
             c->driving?"W Accelerate   S Brake / reverse   A D Steer   E Horn   Q R Radio   F Exit":
                        "WASD Move   E Interact   F Drive",
             app_shortcut_available(a,'O')?"   O World":"",
             !c->driving && app_shortcut_available(a,'B')?"   B Build":"",
             !c->driving && app_shortcut_available(a,'C')?"   C Craft":"");
    float hs=1.2f;
    int available=vw-(map+40);
    if (a->pad.active) hint=app_controller_hint(a,pad_hint,sizeof(pad_hint));
    int tw=ui_text_width(u,hint,hs);
    if (c->driving) available-=180;
    if (tw>available && available>0) hs*= (float)available/(float)tw;
    tw=ui_text_width(u,hint,hs);
    int hx=map+30+(available-tw)/2;
    ui_round(u,hx-8,vh-25,tw+16,19,6,0x111b26,170);
    ui_text(u,hx,vh-21,hint,0xe4eaf0,hs);

    int chat_y=vh-map-35;
    for (int i=7;i>=0;i--) {
        if (!a->chat[i][0] || a->now-a->chat_time[i]>15) continue;
        int width=ui_text_width(u,a->chat[i],1.5f);
        ui_round(u,12,chat_y-3,OG_MIN(width+12,vw-24),19,6,0x111b26,190);
        ui_text(u,18,chat_y,a->chat[i],0xffffff,1.5f);
        chat_y-=21;
    }
    if (a->hosting || a->joined) {
        OgSessionStats s;
        memset(&s,0,sizeof(s));
        og_session_stats(a->session,&s);
        snprintf(buf,sizeof(buf),"Multiplayer - %u connected",s.connected_peers);
        int width=ui_text_width(u,buf,1.25f);
        ui_round(u,vw-width-24,70,16+width,23,6,0x111b26,200);
        ui_text(u,vw-width-16,77,buf,0xffffff,1.25f);
    }
    civ_hud(a);
}

static void full_map(App *a) {
    AppUI *u=&a->ui;
    OgWorld *w=a->session?og_session_world(a->session):NULL;
    int vw=(int)((float)a->renderer.width/u->scale);
    int vh=(int)((float)a->renderer.height/u->scale);
    ui_rect(u,0,0,vw,vh,0x0d141d,245);
    if (!w) return;
    if (a->civ.world_map && w->civ && w->civ->rng) { civ_world_map(a); return; }
    int country=og_country_at(a->body.position.x,a->body.position.z);
    double ox,oz;
    og_country_center(country,&ox,&oz);
    int32_t obx=(int32_t)(ox/80),obz=(int32_t)(oz/80);
    int size=OG_MIN(vh-100,vw-300);
    if (size<180) size=OG_MAX(1,OG_MIN(vh-150,vw-48));
    int x=24,y=60;
    if (vw<size+300) x=(vw-size)/2;
    double extent=OG_CITY_EDGE+50;
    double scale=2*extent/size;
    ui_text(u,x,20,w->civ&&w->civ->rng?w->civ->countries[country].capital:"City map",0xffffff,3);

    /* Draw blocks as filled rectangles; roads are the background. */
    ui_rect(u,x,y,size,size,0x526f4b,256);
#define MAPX(wx) (x+(int)((extent-((wx)-ox))/scale))
#define MAPY(wz) (y+(int)((extent-((wz)-oz))/scale))
    int left=MAPX(ox+OG_CITY_EDGE+14),right=MAPX(ox-OG_CITY_EDGE-14);
    int top=MAPY(oz+OG_CITY_EDGE+14),bottom=MAPY(oz-OG_CITY_EDGE-14);
    ui_rect(u,left,top,right-left,bottom-top,0x9aa1a6,256);
    for (int32_t bx=obx+OG_CITY_MIN;bx<=obx+OG_CITY_MAX;bx++) {
        for (int32_t bz=obz+OG_CITY_MIN;bz<=obz+OG_CITY_MAX;bz++) {
            int x0=MAPX(bx*80+70),x1=MAPX(bx*80+10);
            int y0=MAPY(bz*80+70),y1=MAPY(bz*80+10);
            bool park=og_city_park(w->seed,bx,bz);
            ui_rect(u,x0,y0,x1-x0,y1-y0,park?0x5f9b61:0x3c4652,256);
            for (int s=0;s<4;s++) {
                OgBuilding b;
                if (!og_city_building(w->seed,bx,bz,s,&b)) continue;
                OgVec3 p=og_city_point(&b,-b.width*.5,0);
                OgVec3 q=og_city_point(&b,b.width*.5,b.depth);
                int ax=MAPX(OG_MAX(p.x,q.x)),cx=MAPX(OG_MIN(p.x,q.x));
                int ay=MAPY(OG_MAX(p.z,q.z)),cy=MAPY(OG_MIN(p.z,q.z));
                uint32_t color=0x59616d;
                if (b.type==OG_BLD_OFFICE) color=0x426f91;
                else if (b.type==OG_BLD_CAFE) color=0xc58b50;
                else if (b.type==OG_BLD_RESTAURANT) color=0xb7655b;
                else if (b.type==OG_BLD_SHOP) color=0x5e9187;
                ui_rect(u,ax,ay,OG_MAX(1,cx-ax),OG_MAX(1,cy-ay),color,256);
            }
        }
    }
    /* Outgoing country roads. */
    int road=OG_MAX(2,(int)(8/scale));
    ui_rect(u,MAPX(ox+4),y,road,OG_MAX(0,top-y),0x8b9298,256);
    ui_rect(u,MAPX(ox+4),bottom,road,OG_MAX(0,y+size-bottom),0x8b9298,256);
    ui_rect(u,x,MAPY(oz+4),OG_MAX(0,left-x),road,0x8b9298,256);
    ui_rect(u,right,MAPY(oz+4),OG_MAX(0,x+size-right),road,0x8b9298,256);

    float mx=(float)u->in.mouse_x/u->scale,my=(float)u->in.mouse_y/u->scale;
    if (mx>=x && my>=y && mx<x+size && my<y+size) {
        double wx=ox+extent-(mx-x)*scale,wz=oz+extent-(my-y)*scale;
        int32_t bx=(int32_t)floor(wx/80),bz=(int32_t)floor(wz/80);
        const char *label=og_city_district(wx,wz);
        OgBuilding chosen;
        bool found=false;
        for (int s=0;s<4;s++) {
            if (og_city_building(w->seed,bx,bz,s,&chosen) &&
                og_city_inside(&chosen,(OgVec3){wx,OG_CITY_GROUND,wz})) {
                label=chosen.name; found=true; break;
            }
        }
        if (og_city_park(w->seed,bx,bz)) label="Park";
        int tw=ui_text_width(u,label,1.25f);
        int tx=OG_CLAMP((int)mx+12,4,OG_MAX(4,vw-tw-12));
        ui_rect(u,tx-4,(int)my+12,tw+8,20,0x101820,235);
        ui_text(u,tx,(int)my+16,label,0xffffff,1.25f);
        if (u->in.mouse_pressed[0] && !u->consumed_click) {
            u->consumed_click=true;
            if (found) set_waypoint(a,&chosen);
            else {
                a->city.waypoint=true;
                a->city.waypoint_pos=(OgVec3){wx,og_world_height(w,wx,wz),wz};
                og_copy(a->city.waypoint_name,sizeof(a->city.waypoint_name),label);
            }
        }
    }

    OgVec3 dest;
    if (city_destination(a,&dest,NULL,0)) {
        int dx=OG_CLAMP(MAPX(dest.x),x,x+size),dy=OG_CLAMP(MAPY(dest.z),y,y+size);
        marker(u,dx,dy,5,0xffd34f);
    }
    OgVec3 p=a->body.position;
    int px=OG_CLAMP(MAPX(p.x),x,x+size),py=OG_CLAMP(MAPY(p.z),y,y+size);
    marker(u,px,py,5,0x45c8ff);
    app_pointer(a,px,py);
    ui_text(u,x+size-15,y+5,"N",0xffffff,1.5f);

    int side=x+size+24;
    if (side+180<vw) {
        u->x=side; u->y=y; u->width=vw-side-24;
        u->panel_x=side; u->panel_y=y; u->panel_w=u->width; u->panel_h=size;
    } else {
        u->x=x; u->y=y+size+8; u->width=size;
        u->panel_x=x; u->panel_y=u->y; u->panel_w=size; u->panel_h=40;
    }
    u->clip_top=0; u->clip_bottom=vh;
    u->content_height=0;
    if (side+180<vw && vh>=560) {
        ui_label_color(a,"Legend",0xffffff);
        static const struct { const char *name; uint32_t color; } legend[]={
            {"You",0x45c8ff},{"Destination",0xffd34f},{"Offices",0x426f91},
            {"Apartments",0x59616d},{"Cafes",0xc58b50},{"Restaurants",0xb7655b},
            {"Shops",0x5e9187},{"Parks",0x5f9b61}
        };
        for (size_t i=0;i<OG_ARRAY_LEN(legend);i++) {
            ui_rect(u,u->x,u->y+2,12,12,legend[i].color,256);
            ui_text(u,u->x+22,u->y+2,legend[i].name,0xdce5ed,1.4f);
            u->y+=24;
        }
        u->y+=12;
        ui_label(a,"Click the map to set a waypoint. Timed activities and deliveries take priority.");
    }
    if (ui_button(a,"World map")) { a->civ.world_map=true; return; }
    if (side+180<vw) {
        if (ui_button(a,"Clear waypoint")) a->city.waypoint=false;
        if (ui_button(a,"Phone")) { app_screen(a,SCR_PHONE); return; }
    }
    if (ui_button(a,"Close map")) app_screen(a,SCR_PLAY);
#undef MAPX
#undef MAPY
}

static void city_origin(App *a,int32_t *ox,int32_t *oz) {
    double x,z;
    og_country_center(og_country_at(a->body.position.x,a->body.position.z),&x,&z);
    *ox=(int32_t)(x/80); *oz=(int32_t)(z/80);
}

static bool nearest_business(App *a,int type,OgBuilding *out) {
    OgWorld *w=og_session_world(a->session);
    if (!w) return false;
    double best=1e30;
    bool found=false;
    int32_t ox,oz;
    city_origin(a,&ox,&oz);
    for (int32_t bx=ox+OG_CITY_MIN;bx<=ox+OG_CITY_MAX;bx++)
        for (int32_t bz=oz+OG_CITY_MIN;bz<=oz+OG_CITY_MAX;bz++)
            for (int s=0;s<4;s++) {
                OgBuilding b;
                if (!og_city_building(w->seed,bx,bz,s,&b) || b.type!=type) continue;
                if (type==OG_BLD_APARTMENT && !b.enterable) continue;
                double d=dist2(og_city_point(&b,0,0),a->body.position);
                if (d<best) { best=d; *out=b; found=true; }
            }
    return found;
}

static void phone(App *a) {
    CityGame *c=&a->city;
    OgWorld *w=a->session?og_session_world(a->session):NULL;
    OgMember *m=city_member(a);
    char buf[256];
    if (!w || !m) { app_screen(a,a->session?SCR_PLAY:SCR_MAIN); return; }
    static const char *const titles[]={"Phone","Phone - Contacts and chat","Phone - Activities","Phone - Belongings"};
    ui_panel(a,titles[OG_CLAMP(c->phone_tab,0,3)]);
    snprintf(buf,sizeof(buf),"Cash $%u     Energy %u%%     Deliveries %u",
             (unsigned)m->life.cash,(unsigned)m->life.energy,(unsigned)m->life.deliveries);
    ui_label_color(a,buf,0x8de3a5);

    if (c->phone_tab!=0) {
        if (ui_button(a,"Back to phone")) { c->phone_tab=0; a->ui.focus=0; a->ui.scroll=0; return; }
    }
    switch (c->phone_tab) {
    case 0:
        if (ui_button(a,"Map")) { app_screen(a,SCR_MAP); return; }
        if (w->civ && w->civ->rng) {
            static const struct { const char *label; int page; } apps[]={
                {"Bank",P_BANK},{"Markets",P_MARKET},{"Jobs",P_WORK},{"Business",P_BUSINESS},{"Countries",P_COUNTRIES},{"All world apps",P_HOME}
            };
            for (size_t i=0;i<OG_ARRAY_LEN(apps);i++)
                if (ui_button(a,apps[i].label)) { civ_open(a,apps[i].page); return; }
        }
        if (ui_button(a,"Contacts and chat")) { c->phone_tab=1; a->ui.focus=0; return; }
        if (ui_button(a,"Activities and deliveries")) { c->phone_tab=2; a->ui.focus=0; return; }
        if (ui_button(a,"Belongings")) { c->phone_tab=3; a->ui.focus=0; return; }
        if (ui_button(a,c->first_person?"Switch to third-person camera":"Switch to first-person camera")) {
            c->first_person=!c->first_person;
            return;
        }
        break;
    case 1: {
        ui_label_color(a,"Nearby services",0xffffff);
        static const int types[]={OG_BLD_CAFE,OG_BLD_RESTAURANT,OG_BLD_SHOP,OG_BLD_APARTMENT};
        static const char *const labels[]={"Nearest cafe","Nearest restaurant","Nearest shop","Nearest apartments"};
        for (int i=0;i<4;i++) {
            OgBuilding b;
            if (!nearest_business(a,types[i],&b)) continue;
            snprintf(buf,sizeof(buf),"%s: %.50s",labels[i],b.name);
            if (ui_button(a,buf)) {
                set_waypoint(a,&b);
                app_notice(a,"Waypoint set: %.100s",b.name);
                app_screen(a,SCR_PLAY);
                return;
            }
        }
        ui_label_color(a,"People in this world",0xffffff);
        OgPlayerView players[OG_MAX_MEMBERS];
        size_t n=og_session_players(a->session,players,OG_MAX_MEMBERS);
        for (size_t i=0;i<n;i++) {
            snprintf(buf,sizeof(buf),"%.31s - %s",players[i].name,
                     players[i].local?"you":players[i].online?"online":"offline");
            ui_label(a,buf);
        }
        ui_label_color(a,"Recent messages",0xffffff);
        for (int i=0;i<8;i++) if (a->chat[i][0]) ui_label(a,a->chat[i]);
        if (ui_button(a,"Write a message")) {
            a->chat_input[0]=0;
            app_screen(a,SCR_CHAT);
            return;
        }
        break;
    }
    case 2:
        if (m->life.delivery) {
            OgBuilding b;
            if (og_city_building(w->seed,m->life.dest_x,m->life.dest_z,m->life.dest_slot,&b)) {
                snprintf(buf,sizeof(buf),"Deliver the package to %.60s. Reward: $%u. Distance: %.0f m.",
                         b.name,(unsigned)m->life.reward,dist2(og_city_point(&b,0,-1),a->body.position));
                ui_label(a,buf);
                snprintf(buf,sizeof(buf),"Follow the yellow marker, then press %s at the entrance or inside.",
                         cl_pad_key(&a->pad,"E"));
                ui_label(a,buf);
            }
            if (ui_button(a,"Cancel delivery")) { simple(a,OG_ACT_CANCEL_DELIVERY,0); c->waypoint=false; return; }
        } else {
            ui_label(a,"Courier work: carry a package to another business and get paid on arrival.");
            if (ui_button(a,"Accept a delivery job")) {
                if (simple(a,OG_ACT_START_DELIVERY,0)) {
                    app_notice(a,"Delivery requested. Follow the yellow marker.");
                    app_screen(a,SCR_PLAY);
                }
                return;
            }
        }
        ui_label(a,"Explore the city, visit cafes, restaurants and shops, and talk to residents. Apartment lobbies are places to rest.");
        if (ui_button(a,"Navigate to a park")) {
            double best=1e30;
            int32_t ox,oz;
            city_origin(a,&ox,&oz);
            for (int32_t bx=ox+OG_CITY_MIN;bx<=ox+OG_CITY_MAX;bx++)
                for (int32_t bz=oz+OG_CITY_MIN;bz<=oz+OG_CITY_MAX;bz++)
                    if (og_city_park(w->seed,bx,bz)) {
                        OgVec3 p={bx*80.0+40,OG_CITY_GROUND,bz*80.0+20};
                        double d=dist2(p,a->body.position);
                        if (d<best) { best=d; c->waypoint=true; c->waypoint_pos=p; }
                    }
            og_copy(c->waypoint_name,sizeof(c->waypoint_name),"Park");
            app_screen(a,SCR_PLAY);
            return;
        }
        break;
    case 3:
        for (int i=0;i<OG_LIFE_ITEMS;i++) {
            snprintf(buf,sizeof(buf),"%s: %u%s",og_city_item_name(i),(unsigned)m->life.items[i],
                     i==OG_ITEM_FLOWERS?" (give to a pedestrian)":" - use");
            if (ui_button_enabled(a,buf,m->life.items[i]>0 && i!=OG_ITEM_FLOWERS)) {
                if (simple(a,OG_ACT_USE_ITEM,(uint32_t)i))
                    app_notice(a,"You enjoyed the %.60s.",og_city_item_name(i));
                return;
            }
        }
        ui_label(a,"Buy food and other items by talking to shopkeepers inside businesses.");
        break;
    default: break;
    }
    if (ui_button(a,"Close phone")) app_screen(a,SCR_PLAY);
}

static void dialogue(App *a) {
    CityGame *c=&a->city;
    OgMember *m=city_member(a);
    if (!m) { app_screen(a,SCR_PLAY); return; }
    ui_panel(a,c->speaker);
    ui_label_color(a,c->dialogue,0xffffff);
    a->ui.y+=8;
    char buf[200];

    if (c->dialogue_type==CITY_TARGET_SHOP) {
        OgBuilding *b=&c->dialogue_building;
        for (int choice=0;choice<2;choice++) {
            int item=og_city_business_item(b,choice);
            int price=og_civ_shop_price(og_session_world(a->session),member_index(a),item);
            snprintf(buf,sizeof(buf),"Buy %s - $%d",og_city_item_name(item),price);
            if (ui_button_enabled(a,buf,m->life.cash>=(uint32_t)price)) {
                OgAction act;
                memset(&act,0,sizeof(act));
                act.type=OG_ACT_BUY;
                act.x=b->bx; act.z=b->bz; act.y=b->slot; act.amount=(uint32_t)choice;
                if (send_action(a,&act)) {
                    snprintf(c->dialogue,sizeof(c->dialogue),"Thank you! One %s. You can find it under Belongings on your phone.",
                             og_city_item_name(item));
                    cl_audio_play(&a->audio,CL_SND_COLLECT,.5f,0);
                }
                return;
            }
        }
        if (ui_button(a,"Browse the commodity market")) { civ_open(a,P_MARKET); return; }
        if (!m->life.delivery && ui_button(a,"Ask for a delivery job")) {
            if (simple(a,OG_ACT_START_DELIVERY,0)) app_screen(a,SCR_PLAY);
            return;
        }
    } else {
        if (ui_button(a,"Ask about the neighborhood")) {
            static const char *const info[]={
                "Downtown has the tallest offices. The parks are marked in green on your map.",
                "Cafes, restaurants and shops with open doors are where you can buy food.",
                "The main avenues run all the way out to the countryside. Drive carefully!",
                "Most people here know each other from the neighborhood. Welcome to the city."
            };
            og_copy(c->dialogue,sizeof(c->dialogue),info[(unsigned)(c->dialogue_line++)%4]);
            return;
        }
        OgWorld *w=og_session_world(a->session);
        if (w && w->civ && w->civ->rng) {
            int country=og_country_at(a->body.position.x,a->body.position.z);
            CivCountry *n=&w->civ->countries[country];
            if (ui_button(a,"Ask about politics")) {
                snprintf(c->dialogue,sizeof(c->dialogue),"%s leads %s. %s",n->leader,n->name,
                         n->approval>60?"Most of us think they're doing well.":n->approval<40?"People are unhappy with the government.":"Opinions are mixed.");
                return;
            }
            if (ui_button(a,"Ask about the economy")) {
                snprintf(c->dialogue,sizeof(c->dialogue),"Food costs %u %s these days. Unemployment is %.1f%%.",
                         (unsigned)og_civ_price(w->civ,country,CIV_FOOD),n->code,n->unemployment/10.0);
                return;
            }
            if (ui_button(a,"Ask about sports")) {
                CivTeam *t=&w->civ->teams[country];
                snprintf(c->dialogue,sizeof(c->dialogue),"I support %s. They've won %u matches this season.",t->name,t->wins);
                return;
            }
            if (ui_button(a,"Make friends")) {
                if (civ_send(a,CIV_OP_SOCIALIZE,0,0,0))
                    og_copy(c->dialogue,sizeof(c->dialogue),"It was great talking with you. Let's meet again.");
                return;
            }
        }
        if (m->life.items[OG_ITEM_FLOWERS]>0 && ui_button(a,"Give flowers")) {
            if (simple(a,OG_ACT_USE_ITEM,OG_ITEM_FLOWERS))
                og_copy(c->dialogue,sizeof(c->dialogue),"These are lovely, thank you! You've made my day.");
            return;
        }
        if (!m->life.delivery) {
            const char *offer = "I need a package delivered across town. I'll pay you when it arrives. Want the job?";
            if (!strcmp(c->dialogue, offer)) {
                if (ui_button(a,"Accept delivery job")) {
                    if (simple(a,OG_ACT_START_DELIVERY,0)) {
                        app_notice(a,"Delivery accepted. Follow the yellow marker.");
                        app_screen(a,SCR_PLAY);
                    }
                    return;
                }
            } else if (ui_button(a,"Ask about work")) {
                og_copy(c->dialogue,sizeof(c->dialogue),offer);
                return;
            }
        }
    }
    if (ui_button(a,"Goodbye")) app_screen(a,SCR_PLAY);
}

void city_menu(App *a) {
    switch (a->screen) {
    case SCR_MAP: full_map(a); break;
    case SCR_PHONE: phone(a); break;
    case SCR_DIALOGUE: dialogue(a); break;
    default: break;
    }
}

bool city_input(App *a) {
    OgInput *in=&a->ui.in;
    CityGame *c=&a->city;
    if (a->screen==SCR_PLAY) {
        if (!a->player_ready) return false;
        if (in->pressed['V'] && app_shortcut_available(a,'V')) { c->first_person=!c->first_person; in->pressed['V']=false; return true; }
        if (in->pressed['M'] && app_shortcut_available(a,'M')) { in->pressed['M']=false; app_screen(a,SCR_MAP); return true; }
        static const struct { int key, page; } shortcuts[]={{'O',P_HOME},{'J',P_WORK},{'K',P_MARKET},{'N',P_NEWS}};
        for (size_t i=0;i<OG_ARRAY_LEN(shortcuts);i++) {
            int key=shortcuts[i].key;
            if (in->pressed[key] && app_shortcut_available(a,key)) {
                in->pressed[key]=false;
                civ_open(a,shortcuts[i].page);
                return true;
            }
        }
        if ((in->pressed[OG_KEY_TAB] && app_shortcut_available(a,OG_KEY_TAB)) ||
            (in->pressed['P'] && app_shortcut_available(a,'P'))) {
            in->pressed[OG_KEY_TAB]=in->pressed['P']=false;
            c->phone_tab=0;
            app_screen(a,SCR_PHONE);
            return true;
        }
        if (in->pressed[a->settings.keys[CL_ACT_REMOVE]]) {
            in->pressed[a->settings.keys[CL_ACT_REMOVE]]=false;
            toggle_car(a);
            return true;
        }
        for (int d=-1;d<=1 && c->driving;d+=2) {
            int key=a->settings.keys[d<0?CL_ACT_PREVIOUS:CL_ACT_NEXT];
            if (!in->pressed[key]) continue;
            in->pressed[key]=false;
            city_radio(a,d);
            return true;
        }
        if (in->pressed[a->settings.keys[CL_ACT_INVENTORY]]) {
            in->pressed[a->settings.keys[CL_ACT_INVENTORY]]=false;
            if (c->driving) return true; /* the horn; see city_audio.c */
            find_target(a);
            if (c->target_type==CITY_TARGET_CAR) toggle_car(a);
            else open_dialogue(a);
            return true;
        }
        return false;
    }
    if (a->screen==SCR_MAP && in->pressed['M']) {
        in->pressed['M']=false; app_screen(a,SCR_PLAY); return true;
    }
    if (a->screen==SCR_CIV && in->pressed['O'] && app_shortcut_available(a,'O') &&
        a->civ.page!=P_BUSINESS && a->civ.page!=P_GUILD) {
        in->pressed['O']=false; app_screen(a,SCR_PLAY); return true;
    }
    if (a->screen==SCR_PHONE && (in->pressed[OG_KEY_TAB] || in->pressed['P'])) {
        in->pressed[OG_KEY_TAB]=in->pressed['P']=false;
        app_screen(a,SCR_PLAY); return true;
    }
    return false;
}
