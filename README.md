# Canvas Wings

A 2D side-scrolling biplane game in C with [raylib](https://www.raylib.com/). You fly from your
home airstrip over a long rolling landscape, bomb and strafe the enemy's ground targets, fight off
their planes, and get home before the fuel runs out.

![Flying over enemy country](docs/play.png)
![The start menu](docs/menu.png)

## Build and run

```
make run     # first build fetches and compiles raylib 5.5 into vendor/
make test    # headless rules test (./wings --selftest)

make build macos:silicon   # dist/macos-silicon/Canvas Wings.app (Apple Silicon, macOS 11+)
make build macos:intel     # dist/macos-intel/Canvas Wings.app (Intel, macOS 10.13+)
make build                 # both
```

Needs a C compiler, `make` and `git`. Tested on macOS; the Makefile also has Linux link flags.
The app bundles link raylib statically and are ad-hoc signed. There are no Windows or Linux
release builds.

## Playing

Destroy every ground target (huts, fuel depots, factories and tanks) to clear the round. The next
round starts on the same landscape with quicker tank guns. The first two rounds have no enemy
planes; one joins in round three and a second in round five, and they get sharper each round.
There is no last round: play for the best score, which is saved.

| Key | Action |
| --- | --- |
| `,` or Left | Rotate the nose counter-clockwise (nose up when flying right) |
| `/` or Right | Rotate the nose clockwise |
| `.` | Flip the plane over; standing still on the ground, turn round |
| `X` or Up | More throttle |
| `Z` or Down | Less throttle |
| Space | Machine gun |
| `B` | Drop a bomb |
| `H` | Autopilot: fly home and land (touch any flight key to take over) |
| `S` | Sound on or off |
| `P` / Esc | Pause / back to the menu |

Things to know:

- You steer by rotating the nose, and the plane goes where it points. Climbing costs speed and
  diving gives it back.
- Below the red mark on the speed gauge the plane **stalls**: the nose drops and the controls go
  dead until the dive has rebuilt speed. Near the ground that is a crash.
- Bombs keep the plane's forward speed, so let go well before you are over the target.
- To **land**, come in to your own runway shallow, slow and wheels-down. Facing left, that means
  flipped. Stop with the throttle closed and the ground crew refuel, rearm and repair you.
- You lose a life by crashing, being shot down, colliding, or running the tank dry.
- The strip along the bottom shows fuel, ammunition, bombs and speed, a mini-map of the whole
  world (you in white, enemy planes orange, targets red, home strip teal), score, lives and armour.

You have three lives, and your plane can take three bullet hits before it goes down.

## Not included

Network multiplayer. The game is single player against computer-flown planes.

## Code

| File | What is in it |
| --- | --- |
| `src/main.c` | Window, input, menu, pause, best score |
| `src/game.c` | Rules: player, shots, bombs, targets, rounds, autopilot |
| `src/plane.c` | The flight model shared by the player and the enemy |
| `src/enemy.c` | Enemy pilots |
| `src/world.c` | The landscape and where the targets stand |
| `src/render.c` | All drawing: world, planes, effects, HUD, mini-map, menu |
| `src/sound.c` | Sounds, synthesised at start-up (no audio files) |
| `src/selftest.c` | Headless tests of the rules |

`./wings --shot name.png [frames]` flies a short scripted demo and saves a picture.
