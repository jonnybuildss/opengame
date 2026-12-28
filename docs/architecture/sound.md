# Sound

Everything that the game plays is calculated while it runs: there are no
recordings, and no sound files to download. The code is in `src/audio/`, with its
interface in `include/og/sound.h`. `src/gameplay/city_audio.c` connects it to the
city.

| File | Contents |
| --- | --- |
| `dsp.h`, `effects.c` | Oscillators, filters, noise, delays, reverb, echo and chorus |
| `instruments.c` | Voices and drums that play notes |
| `songs.c` | Writes songs: chords, melody, structure and title |
| `stations.c` | The radio stations and their instruments |
| `radio.c` | Plays the song that a station has on air |
| `street.c` | Engine, traffic, horns, wind, rain, birds and the city's hum |
| `mixer.c`, `audio.c` | Combine everything on a thread of its own |

## Mixing

Sound is calculated in blocks of 64 frames at 48 kHz, in stereo. A thread owns the
sound device and keeps 40 to 60 ms ready, so a slow frame does not interrupt the
sound. It goes first when the computer is busy (`og_thread_urgent`). The mixer needs
about 1 % of one processor core and 550 KB, and allocates nothing after it has
started. If there is no sound device, the thread looks for one every two seconds. A
device that is lost is replaced at once, and one that takes no sound for five
seconds counts as lost. Headphones can therefore be connected and disconnected at
any time.

Once per frame, `city_sound` fills in a `ClScene`: where the player is, how the
car moves, which cars are near, and which music plays. `cl_audio_scene` hands it to
the thread. Positions and speeds continue between two frames. Everything else
glides to its new value, because sudden changes are audible as clicks.

Short sounds such as steps, doors and crashes come from the assets and are started
with `cl_audio_play`. Code that replaces or frees assets must hold `cl_audio_lock`.

There are four volumes: master, effects, music and ambient. If a player or an update
replaces `ambient.ogsnd`, that recording plays instead of the calculated
surroundings.

## Radio

A station is an entry in `og_stations`. It describes a style: chords, rhythms,
instruments and a range of speeds. `og_song_write` turns the station and the number
of a song into a complete song, always the same one for the same number. Songs have
an introduction, verses, choruses, a break and an ending, and last 160 seconds
together with the station's signature.

Which song is on air, and at which position, follows from the clock of the world.
Everyone who listens to a station in the same world therefore hears the same music
at the same time, and nothing about it has to be sent. The host counts the ticks of
the world. Other players receive the count when the world changes, keep time on
their own in between, and find out how fast the host counts.

Music plays in the player's car, in cafes, restaurants and shops, from some passing
cars and, quietly, in the main menu. Only one source is heard at a time.

### Adding a station

Copy an entry in `stations.c` and change it. The number of stations is counted
automatically. New stations belong at the end, because settings store the number of
the chosen one.

- `verse`, `chorus`: up to three sets of chords each. A set has one chord for each
  bar and is repeated to fill eight bars, so it has 1, 2, 4 or 8 chords. Write them
  as `Am`, `F`, `Bbmaj7` or `G7`, in the key of `home`.
- `scale`: the notes of the melody, in semitones above `home`.
- Rhythms have one character for each of the `steps` in a bar: `X` loud, `x`
  normal, `o` soft, `-` hold the note, `.` silence. Drums can also use `r` for a
  roll. `bass` names the note instead: `1`, `3`, `5`, `7` of the chord, `8` an octave
  up, `a` approaches the next chord. `tune` covers two bars.
- `mix` adjusts the loudness of drums, bass, keys, pad, run and tune in decibels.
- `places` lists where the station is heard besides the player's radio.
- `first` and `second` are the words for song titles.

`test_sound` checks that rhythms have the right length, that every chord can be
read, that long notes fit their chords, and that the station is about as loud as the
others.

## Street

The engine has five gears; its pitch follows the speed of the car, and its force the
accelerator. Up to 24 other cars are heard from their direction. Their pitch rises
when they approach and falls when they leave. Drivers who have to wait behind the
player honk. Birds sing by day, crickets at night. Walls keep out high tones and
most of the volume.

`rain` and `wind` in `ClScene` are ready for weather. The city sets only `wind`.
