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

Destroy every target (huts, fuel depots, factories, tanks and the gunboats on the lakes) to clear
the round, then fly home: the next round starts only once you have landed and stopped, and in a
two-player game once both of you have. The view then fades out and comes up again on the next
round's map. There are eight rounds, each with a whole map of its own that is the same every time
you play it, and each harder than the last: higher peaks and more of them, steeper and more
broken ground, wider lakes, a shorter runway in a tighter valley, more rocks and birds and
quicker guns. The first two rounds have no enemy planes; one joins in round three and a second in round
five, and they get sharper each round. Clear the eighth and land to win; the best score is
saved.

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
| `F` | Full screen or a window (the game starts full screen) |
| `P` / Esc | Pause / back to the menu |

Things to know:

- You steer by rotating the nose, and the plane goes where it points. Climbing costs speed and
  diving gives it back.
- Below the red mark on the speed gauge the plane **stalls**: the nose drops and the controls go
  dead until the dive has rebuilt speed. Near the ground that is a crash.
- Bombs keep the plane's forward speed, so let go well before you are over the target.
- To **land**, come in to your own runway shallow, slow and wheels-down. Facing left, that means
  flipped. Too fast or too hard and the plane **bounces**: it hops back into the air a little
  slower and settles again by itself if you leave the nose alone, so start early on the runway.
  Open ground and hillsides bounce you too, at the cost of one **armour** each time (the bounce
  that takes your last one destroys the plane), as long as you touch wheels-down, shallow to the
  slope and fast enough to keep flying, but you can only land on the airfield: the runway and
  the level ground just off its ends. The wheels forgive a good deal there, including running
  out of speed a little above the ground, and rolling slowly off the end only stops you. A steep
  dive, a stall from any height or wheels-up is still a crash. Stop with the throttle closed and the ground crew refuel,
  rearm and repair you.
- **Lakes** cannot be bounced off or landed on: touch the water and the plane is lost.
- **Rocks** lie on stretches of open ground. Touch down on them and the plane is flung up
  nose-high and much slower, its nose swinging and the controls heavy for a second or two; too
  slow and it is wrecked.
- **Birds** fly in flocks over the enemy's country. Fly into one and it goes through the engine:
  the first two strikes each cost power, the third stops it. The ENGINE lights show what is left,
  and the ground crew mend it when you are parked at home. Birds can be shot.
- You lose a life by crashing, being shot down, colliding, or running the tank dry.
- The strip along the bottom shows fuel, ammunition, bombs and speed, a mini-map of the whole
  world (you in white, enemy planes orange, targets red, home strip teal), score, lives and armour.

You have three lives, and your plane can take three bullet hits before it goes down.

## Two players

Two players on the same local network can fly together against the enemy. One chooses
**Host a game** and waits; the other chooses **Join a game**, picks the host from the list (or
types the address the host's screen shows) and presses Enter. `./wings --host` and
`./wings --join <address>` do the same without the menu.

- Both fly from the same airstrip. The guest's plane has orange trim and the mini-map shows your
  wingman as a steady dot.
- Each pilot has their own fuel, ammunition, bombs, armour and three lives. The score is shared,
  and the game ends when both are out. Your guns cannot hurt your wingman; your bombs can.
- If the guest leaves, the host carries on alone. If the host leaves, the game ends for the guest.
- There is no pause in a two-player game, and it does not count towards the best score.

The host runs the game and sends the state of play to the guest over TCP port 47800; hosts
announce themselves on UDP port 47801. The guest does not wait for the host's word to see its own
controls take hold: it flies the game on from each state it is sent. macOS may ask each player to allow local network access
or incoming connections the first time. Both players need the same build, and it is meant for a
local network, not the internet. macOS and Linux only.

## Code

| File | What is in it |
| --- | --- |
| `src/main.c` | Window, input, menu, host and join screens, pause, best score |
| `src/game.c` | Rules: player, shots, bombs, targets, rounds, autopilot |
| `src/plane.c` | The flight model shared by the player and the enemy |
| `src/enemy.c` | Enemy pilots |
| `src/world.c` | Each round's landscape: hills, lakes, rocks, and where the targets stand |
| `src/birds.c` | The flocks of birds |
| `src/render.c` | All drawing: world, planes, effects, HUD, mini-map, menu |
| `src/net.c` | Two-player networking: sockets, finding hosts, sending the state of play, the guest flying on ahead |
| `src/screen.c` | Full screen, covering the whole display on a Mac |
| `src/sound.c` | Sounds, synthesised at start-up (no audio files) |
| `src/selftest.c` | Headless tests of the rules |

`./wings --shot name.png [frames]` flies a short scripted demo and saves a picture.
