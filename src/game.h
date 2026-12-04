#ifndef GAME_H
#define GAME_H

#include "raylib.h"
#include <stdbool.h>

/* Everything is laid out for a 1280x720 picture and scaled to fit the window. */
#define SCREEN_W 1280
#define SCREEN_H 720
#define HUD_H    110                    /* gauges and mini-map strip along the bottom */
#define VIEW_H   (SCREEN_H - HUD_H)     /* the part of the picture that shows the world */

#endif
