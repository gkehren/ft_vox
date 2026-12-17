# High Trail · solo experiment

**A place you build should change how you move through it.** There is no
quest lock: make a bridge, run a road across a valley, challenge a ram or
look for bamboo in the wild. The field card sets one optional goal: launch
from a bamboo block and land at least **8 m** away in one jump.

## Start

Use the usual [game build](building.md), not the server. From the directory
containing the executable:

```sh
./ft_vox --expedition --seed 42
# Windows PowerShell:
.\ft_vox.exe --expedition --seed 42
```

This starts a transient world directly. To keep construction and inventory,
add `--world high-trail-test` with a **new** save name. Use the same flag
and world on the next launch. Existing saves are not migrated, but actions
in an existing world would be real edits. A conflicting explicit seed still
uses the engine's transient fallback. The game menu is not a mode selector:
opening another world through the normal menu starts normal play.

## A five-to-ten-minute playtest

1. **Start on foot.** If the creative label is visible, reach clear ground
   and press **V**. Use **C** to recapture the mouse. Look for an open
   stretch with at least ten blocks of landing room. Clear tall grass that
   interrupts your aim. Avoid digging holes in the intended runway.
2. **Make two bricks.** Left-click four soil blocks beside the runway;
   grass blocks drop dirt. Walk over the little drops after their pickup
   delay. The first card counts material across the whole backpack. Press
   **F** twice. A brick in the active slot doubles hit damage.
3. **Call a ram.** Press **R** to page 2. Aim at the *top* of a dry,
   clear block roughly three metres away and press **F**. A sheep winds up
   for 1.2 s, then pursues you. Aim at the body to check its name and HP.
   Click **LMB** three times with the brick, spacing strikes by at least
   0.32 s and tracking its little hop. Sidestep if necessary. A body check
   sends you backwards and delays your next strike by 0.55 s.
4. **Build your launch.** Walk over the two dropped bamboo stalks. Press
   **R** to page 3 and **F** to use them and your remaining brick. Aim
   down and **RMB** to place the bamboo block on your runway. Products
   already on the hotbar are selected automatically. Otherwise use **E**
   to move them, then **1–9** or the wheel to select. **Q** drops one.
5. **Beat eight metres.** Jump onto the pad normally. Let go of Space.
   Wait for the launch hint. Face the landing, start a short **Shift+W**
   run-up and tap **Space** while the centre of your feet is still on the
   pad. Keep sprinting. Landing on dry ground records horizontal distance.
   A standing start may come up short. A low roof, water or a clipped
   landing changes the result. Move the pad or build a better approach.
6. **Choose a different route.** Lay a faster stone-brick approach, bridge
   the gap with planks, or carry glass and hold **Space** during descent.
   Try a cultivated route with no fights: harvested bamboo works too.

## Rules and tradeoffs

Press **R** to cycle and **F** to make one batch. Inputs are taken in
slot order, including mixed variants. If the bag cannot hold the whole
output, nothing is spent. The inventory, not the HUD, owns the result.

| Page | Inputs | Output and use |
|---|---|---|
| 1 | 2 dirt, coarse dirt, gravel, sand, red sand or cobblestone | 1 Bricks. Place it or wield for 2 damage instead of 1. |
| 2 | 1 Bricks | Call one ram on dry ground at least 2 m away horizontally. Only one resident ram at a time. Bad aim, blocked space, disabled mobs or a full population cost nothing. |
| 3 | 2 Bamboo Stalk + 1 Bricks | 1 Bamboo Block. Jump speed on top: 15 instead of 8.5 m/s. |
| 4 | 1 log of any tree species | 4 Oak Planks. One construction palette for now. |
| 5 | 2 Cobblestone | 2 Stone Bricks. Ground sprint target: 11 instead of 7 m/s. |
| 6 | 1 Bamboo Stalk + 1 sand or red sand | 1 Glass. Held with Space in dry descent, limits falling speed to 3 m/s. |

The same geometry remains useful after the first jump. Placed **and
naturally occurring** qualifying blocks work. A block can be recovered
with normal mining. Glass is both building material and a reusable wing.
This deliberately tests the *tradeoff* between deploying and carrying a
resource without growing the save or item schema.

- **Aim:** the simulation traces up to 8 m from the walking actor's eye.
  The nearest visible animal takes priority over terrain. A mob beyond
  3.25 m blocks the swing rather than letting it mine through the body.
  A wall, plant, water cell or unreadable terrain cuts off the ray.
  Placement also rejects a cell intersecting a mob.
- **Encounter:** ordinary animals have 3 HP and yield one stalk. The ram
  has 5 HP and yields two. It uses the existing sheep model and terrain
  solver, not a new asset or pathfinder. Its windup and HP are identified
  by aiming at it. If it gets stuck, walk around obstacles. Leaving its
  residency range retires it. No health loss, death, hunger, armor,
  durability, or hostile night waves in this slice.
- **Session:** world edits, inventory and dropped items use the existing
  solo checkpoint. Wildlife, partial hits, recipe page, best distance and
  cooldowns are transient. Flight remains the existing debug escape hatch,
  not a ranked mode. Physical movement effects only apply on foot; switching
  modes resets the in-progress jump. No multiplayer messages, shader changes,
  benchmark defaults or new textures are required.

## Why this path

The first design question was whether to add a parallel skill tree or to
make the world itself the upgrade. The latter lets the player read and
rearrange an improvement. The next problem was access: ambient groups
depend on biome, loaded grass and the population cap. A deliberate call
gives the player a way to start an encounter without a particular biome.
Natural materials keep the traversal route open without combat. Inventory
capacity and real loot still matter. A compact recipe card uses the native
HUD rather than adding a second cursor or menu state.

The next decision should come from a short blind playtest. Does a new player
work out the two uses of a brick? Is the ram's windup readable without
having it under the reticle? Do they change the terrain to improve a jump,
or simply move on? If the route is worth repeating, try a distinct ram
silhouette, a full recipe panel and multi-pad relays before expanding the
item catalog or replicating combat.

## Repeatable checks

```sh
cmake -S . -B build-cpu -DFT_VOX_GRAPHICS=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build build-cpu --config Release --target test_expedition test_gameplay test_mobs
ctest --test-dir build-cpu -C Release -R 'HighTrail|GameplayLoop|Mobs' --output-on-failure
```

`HighTrail` builds an isolated, flat deck above real seed-42 terrain. The
route uses the same primary, place, next and make commands as the game,
plus ordinary controller movement, 60 Hz item updates and mob updates.
The route itself uses no item grants. Separate fixtures exercise capacity,
occlusion, recoil, normal mode, gliding, sprinting, and a fresh save/reopen.
This proves rules, not HUD legibility, natural encounter balance or how a
manual jump feels.

## Graphical smoke on seed 42

These are 960 × 540 previews of the real SDL/Vulkan host on Linux (llvmpipe), not artwork, reference images or a performance comparison.

| Starting with an empty inventory | Calling the ram, brick still equipped |
| --- | --- |
| ![First field card, recipe hints and empty hotbar on snowy terrain](media/high-trail/start.webp) | ![Ram under the reticle, five HP, windup and selected brick](media/high-trail/ram.webp) |

A local harness reused the production input handlers and renderer. It supplied four dirt **only** for the graphical crafting setup. F crafted once even with key repeat; the inventory blocked F, Escape restored play and R advanced the recipe. Looking at a dry top face from the original seed-42 spawn (yaw 170°, pitch −35° on this build) allowed the call. A left click with the remaining brick took the ram from 5 to 3 HP. No dropped HUD items or Vulkan validation errors in the 15 assertions. The graphical smoke stops after that first hit: the full harvest-to-jump route and save/reopen are covered by the separate simulation test above. A real-time human playtest is still needed for windup readability and jump feel.
