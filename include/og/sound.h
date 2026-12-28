#ifndef OG_SOUND_H
#define OG_SOUND_H
#include "og/client.h"

/* Radio, vehicles and background sounds. All of them are calculated while they
 * play. */

#define CL_RADIO_OFF (-1)

typedef struct {
    char title[48], artist[48];
    double position; /* seconds since the song started */
} ClSongInfo;

int cl_radio_count(void);
const char *cl_radio_name(int station);
const char *cl_radio_style(int station);
uint32_t cl_radio_color(int station);
/* The song that a station plays at a time of the shared world clock, in seconds. */
void cl_radio_song(int station, double clock, ClSongInfo *out);

#endif
