#include "game.h"
#include <math.h>
#include <stdlib.h>

/* ---------- sound ----------
   Every sound is worked out from a formula when the game starts; there are no audio files. */

#define RATE 22050
enum { S_GUN, S_DROP, S_BOOM, S_HIT, S_LAND, S_CLEAR, S_SHELL, S_ENGINE, S_COUNT };
static Sound sounds[S_COUNT];
static bool ready, on = true;

static unsigned seed = 7;
static float Noise(void) {
    seed = seed * 1664525u + 1013904223u;
    return ((seed >> 8) & 0xFFFF) / 32767.5f - 1;
}
static float lowpass;                   /* running average, for rumbles */
static float Rumble(float k) { lowpass += (Noise() - lowpass) * k; return lowpass; }
static float Saw(float phase) { return 2 * (phase - floorf(phase)) - 1; }
static float Tri(float phase) { return 2 * fabsf(Saw(phase)) - 1; }

static float Sample(int which, float t, float secs) {
    switch (which) {
    case S_GUN:   return (Noise() * 0.6f + (Saw(t * 170) > 0 ? 0.4f : -0.4f)) * expf(-t * 38);
    case S_DROP:  { float f = 1500 - 1100 * t / secs; return sinf(2 * PI * (1500 * t - 550 * t * t / secs)) * 0.25f * (1 - t / secs) * (f > 0); }
    case S_BOOM:  return (Rumble(0.12f) * 3.0f + sinf(2 * PI * (70 * t - 25 * t * t)) * 0.5f) * expf(-t * 4.5f);
    case S_HIT:   return (sinf(2 * PI * 940 * t) + sinf(2 * PI * 1480 * t)) * 0.3f * expf(-t * 40);
    case S_LAND:  return Rumble(0.2f) * 2.2f * expf(-t * 18) + Rumble(0.2f) * 1.6f * expf(-fabsf(t - 0.12f) * 30);
    case S_CLEAR: {                     /* four rising notes */
        static const float notes[4] = { 392, 494, 587, 784 };
        int n = (int)(t / 0.14f);
        if (n > 3) n = 3;
        float nt = t - n * 0.14f;
        return Tri(t * notes[n]) * 0.4f * expf(-nt * (n == 3 ? 4 : 9));
    }
    case S_SHELL: return (Rumble(0.3f) * 2.0f + sinf(2 * PI * 120 * t) * 0.4f) * expf(-t * 22);
    default:      /* engine: a rough low note chopped by the propeller; whole cycles so it loops cleanly */
        return (Saw(t * 55) * 0.5f + Saw(t * 110.5f) * 0.25f + Noise() * 0.08f) * (0.7f + 0.3f * sinf(2 * PI * 22 * t));
    }
}

static Sound Build(int which, float secs) {
    int n = (int)(secs * RATE);
    short *data = MemAlloc(n * sizeof(short));
    lowpass = 0;
    for (int i = 0; i < n; i++) {
        float v = Sample(which, i / (float)RATE, secs);
        if (which != S_ENGINE && i > n - 200) v *= (n - i) / 200.0f;       /* no click at the end */
        data[i] = (short)(clampf(v, -1, 1) * 30000);
    }
    Wave w = { n, RATE, 16, 1, data };
    Sound s = LoadSoundFromWave(w);
    UnloadWave(w);
    return s;
}

void sound_init(void) {
    InitAudioDevice();
    if (!IsAudioDeviceReady()) return;
    static const float secs[S_COUNT] = { 0.10f, 0.7f, 1.0f, 0.09f, 0.3f, 0.9f, 0.18f, 4.0f };
    for (int i = 0; i < S_COUNT; i++) sounds[i] = Build(i, secs[i]);
    SetSoundVolume(sounds[S_GUN], 0.35f);
    SetSoundVolume(sounds[S_DROP], 0.5f);
    SetSoundVolume(sounds[S_HIT], 0.5f);
    SetSoundVolume(sounds[S_SHELL], 0.6f);
    ready = true;
}

void sound_close(void) {
    if (!ready) return;
    for (int i = 0; i < S_COUNT; i++) UnloadSound(sounds[i]);
    CloseAudioDevice();
}

bool sound_on(void) { return on; }
void sound_toggle(void) {
    on = !on;
    if (!on && ready) for (int i = 0; i < S_COUNT; i++) StopSound(sounds[i]);
}

/* Once a frame: play what the simulation asked for and keep the engine note in step with the plane. */
void sound_frame(const Game *g, int me, bool flying) {
    if (!ready || !on) return;
    static const struct { unsigned bit; int which; } map[] = {
        { SFX_GUN, S_GUN }, { SFX_DROP, S_DROP }, { SFX_BOOM, S_BOOM }, { SFX_HIT, S_HIT },
        { SFX_LAND, S_LAND }, { SFX_CLEAR, S_CLEAR }, { SFX_SHELL, S_SHELL },
    };
    for (int i = 0; i < 7; i++)
        if (g->sfx & map[i].bit) PlaySound(sounds[map[i].which]);

    const Plane *p = &g->pilots[me].plane;
    bool running = flying && p->alive && g->pilots[me].fuel > 0;
    if (!running) { StopSound(sounds[S_ENGINE]); return; }
    if (!IsSoundPlaying(sounds[S_ENGINE])) PlaySound(sounds[S_ENGINE]);
    SetSoundPitch(sounds[S_ENGINE], 0.55f + p->throttle * 0.45f + p->speed / V_MAX * 0.3f);
    SetSoundVolume(sounds[S_ENGINE], 0.10f + p->throttle * 0.14f);
}
