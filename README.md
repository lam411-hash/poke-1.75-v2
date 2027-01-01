# TamaPoke -- Fun Pack

[![Flash in browser](https://img.shields.io/badge/flash-in%20browser-FF6B00?logo=googlechrome&logoColor=white)](https://lam411-hash.github.io/poke-1.75-v2/web/)
[![MakerWorld](https://img.shields.io/badge/MakerWorld-3D%20case-00AE42?logo=bambulab&logoColor=white)](https://makerworld.com/es/models/2937822-tamapoke-a-pokemon-pokeball-tamagotchi)
![Board](https://img.shields.io/badge/board-ESP32--S3%20round%20AMOLED-E7352C?logo=espressif&logoColor=white)
![Firmware](https://img.shields.io/badge/firmware-v3.14--funpack.97--walk6-8A2BE2)
![Code](https://img.shields.io/badge/code-MIT-blue)
![Languages](https://img.shields.io/badge/languages-8-FFCB05)
[![Stars](https://img.shields.io/github/stars/botero50/TamaPoke?style=flat&logo=github&color=yellow)](https://github.com/botero50/TamaPoke/stargazers)

A Pokémon virtual pet in a 3D-printed Pokéball: raise it, feed it, play 28 minigames,
dress it up, visit places, watch the real weather outside, and **walk with it to reach
the next gym**. Free and open source,
in 8 languages (Spanish, English, French, German, Italian, Portuguese, Chinese, Korean),
and installed straight from your browser.

<table>
<tr>
<td align="center" width="50%"><img src="docs/funpack/tour-life.gif" width="300" alt="Life with your Pokémon: food, the bath, the broom, the shop, the room and the weather"></td>
<td align="center" width="50%"><img src="docs/funpack/tour-adventure.gif" width="300" alt="Adventures: the map, places, games, missions, steps and gym challenges"></td>
</tr>
<tr>
<td valign="top">

**Life with your Pokémon**
- Your Pokémon talks, gets hungry, sleepy and dirty
- Meals you can buy right from the food menu
- A quick shower, a sponge or a bubble bath, and a broom for the poop
- A shop with food, hats, outfits and furniture
- A room of its own
- The real weather outside, snow included

</td>
<td valign="top">

**Adventures**
- A map of places: Center, garden, lake, beach, school and more
- 28 minigames and an arcade with prizes
- 6 daily missions and a weekly story quest
- A steps panel with your week of walking
- Walk to the next gym: the leader challenges you
- A photo album with favourites

</td>
</tr>
</table>

## 🛠️ Build your own

### What you need
| Part | What for | Notes |
|---|---|---|
| **[Waveshare ESP32-S3-Touch-AMOLED-1.75](https://www.waveshare.com/wiki/ESP32-S3-Touch-AMOLED-1.75)** | The whole pet: round 466×466 screen, touch, motion sensor, clock, audio | Get the **Standard** or **-G** version. **Not "-B"** (its own case does not fit) and not the different "1.75**C**" board. **Alternative:** [this kit on Amazon](https://www.amazon.com/dp/B0F8867487), the same board sold with a speaker and a GPS antenna (the GPS is not used) |
| *Alternative:* **[Waveshare ESP32-S3-Touch-AMOLED-2.06](https://www.waveshare.com/wiki/ESP32-S3-Touch-AMOLED-2.06)** (watch, 410×502) | The same pet on a wrist-style board | **Experimental.** Pick "Watch (2.06")" in the web installer. The main screen is redesigned for the 410×502 glass and its rounded corners; the other screens keep the round layout through a 410-column window, so a few things at the very edge are moved inward. Display, touch, sound and steps are checked on a real board; not yet checked: clock/RTC, battery gauge, microSD. The Pokéball case does not fit this board |
| **microSD card** | The Pokémon sprites | Any size from 1 GB |
| **USB-C data cable** | Installing and charging | A charge-only cable will not be seen by the computer |
| **3D-printed Pokéball case** | The ball | **[Download it on MakerWorld](https://makerworld.com/es/models/2937822-tamapoke-a-pokemon-pokeball-tamagotchi)**, print profiles included (a remix of yoyothechicken's [Pokeball](https://makerworld.com/es/models/839922-pokeball)) |
| Small speaker *(optional)* | Sound and music | Plugs into the board's MX1.25 speaker connector |
| LiPo battery *(optional)* | Using it unplugged, and keeping the clock when unplugged | Check the MakerWorld page for a size that fits the case |
| 2.4 GHz Wi-Fi *(optional)* | The real time and the weather | 5 GHz-only networks will not work |

### Steps
1. **Print the case** from [MakerWorld](https://makerworld.com/es/models/2937822-tamapoke-a-pokemon-pokeball-tamagotchi).
2. **Install the firmware**: open the **[web installer](https://lam411-hash.github.io/poke-1.75-v2/web/)** in Chrome or Edge on a computer, plug the board in and press **Install TamaPoke**. No Arduino and no drivers.
3. **Load the sprites** onto the microSD from the same page (Kanto is enough to start), then restart. The page
   downloads them from [PMD SpriteCollab](https://github.com/PMDCollab/SpriteCollab) on your own computer and converts
   them for the board, so it needs internet and takes a few minutes per region; this repo does not host them.
4. **Optional: Wi-Fi.** On the same page, enter your 2.4 GHz network, so the clock sets itself and the sky shows the real weather.
5. **Assemble** the board into the ball, following the MakerWorld page.

## 🔄 Updating

On the [installer page](https://lam411-hash.github.io/poke-1.75-v2/web/), press **💾 Back up, then install**, then **Install now** with
**"Erase device" unticked**. Your pet, coins and everything it owns carry over. Release notes are on the
[Releases page](https://github.com/lam411-hash/poke-1.75-v2/releases).

## ✨ What the Fun Pack adds

Built on crenberries428's 3.14, all in 8 languages:

- **37 minigames** in six categories: Strength, Speed, Defence, Brain, Fun and Arcade. They get harder as the score climbs.
- **Every Pokemon arrives in its own habitat** (the free "Default background", 36 painted places: savanna, sea, deep sea, river, lake, sky, cave, volcano, snow and more), plus 10 painted spooky sceneries and 2 Christmas ones (fireworks, a tree with twinkling lights) in the shop. The seven biome landscapes (meadow, beach, forest, volcano, mountain, snow, graveyard) are painted pictures too, with their own moving effects (petals, leaves, fireflies, embers, snow, dust, birds) and dimmed at night; without the pack the drawn scenery stays. The creature walks over the whole ground, sideways and in depth, and gets smaller as it goes towards the horizon. Load "Backgrounds" on the SD card from the web installer.
- **They just grow up**: no evolve button, a Pokemon evolves by itself when its time comes. A new game starts in One a day with a new egg every 3 days (Settings > Mode can change it to every day or every 2 days).
- **Regions**: Settings has a switch per region, to choose which ones eggs, trips and visitors come from.
- **Care with real moods**: food (buy a meal right from the food menu), three levels of clean (a quick shower, a sponge game, a bubble bath), **a broom for the poop**, brushing teeth, medicine, colds, stomachaches, boredom and wishes.
- **Restful nights**: asleep, its needs hold, so nobody wakes up to a starving pet.
- **6 daily missions** from 36 kinds, always ones you can do today, and **12 weekly story quests**. Coins for a **shop** with food, toys, 20 hats and outfits, and a **try-on mirror**.
- **A room of its own** with furniture and wallpapers, sceneries for the main screen, trophies, and a **photo album**: star your favourites, delete the rest, and copy the pictures from the SD card to any computer (at most 24 photos, about 2.6 MB).
- **Places to go**: park, store, Pokémon Center, garden, school, lake, kitchen, beach, library, music hall, contest and part-time jobs, each with its own animations (the Center heals with a machine and a jingle).
- **The road to the gym**: walk with the ball and a dial fills at the edge of the screen. When you've walked far enough, the next leader challenges you, about one gym a week, across 7 regions.
- **A steps panel**: today, your last 7 days, the road to the gym, the adventure route and every step you've ever walked.
- **Walking prizes**: coins at 5 000, 10 000 and on up to a million steps walked in total, once each.
- **Finds on the way**: every 500 steps the walk turns up something (a Poke, Great, Ultra or -- 1 in 100 -- Master Ball, a shop food, soap, a seed or a few coins), up to 10 a day. A Master Ball always catches and is never sold.
- **Tall Grass finds**: every wild win and every catch finds one ball or potion, half and half (Poke/Great/Ultra/Master Ball; Potion, Super Potion, Hyper Potion).
- **Potions** heal 20/50/200 HP: in battle from ITEM (or POTIONS in a wild fight's ball menu, using the turn), and from a team member's sheet on the party screen.
- **Settings > Walking**: the steps to the gym and to the Tall Grass can each be Normal, Half, Quarter or None, and the one-badge-a-week wait can be switched off. Old backups restore with everything at Normal.
- **A warning beep** when a need is very low, and **quiet nights**: from 21:00 to 07:00 the ball makes no sound by itself.
- **The Nursery**: two favourites from the party or box leave an egg for the next raising.
- **Wi-Fi time and the real weather**: fog, rain, storms, settling snow, and snow from New York for places where it never snows.
- **It talks**: about 150 things to say, picked by its needs, the weather, the time of day, events and things to do.
- **Family features**: a homework timer, a math quiz, chores, a piggy bank, an alarm, a diary, and parent limits for bedtime and games.
- **Events**: birthdays, Easter, summer, Halloween, winter, weekly story quests and daily mail.
- **Arcade night**: tickets from the games, a prize counter with exclusive prizes, weekly records and bronze/silver/gold badges.
- **Charge current (watch)**: a Settings page that steps the charger from 100 up to 500 mA in steps of 100. 500 mA is the top on purpose: the charger chip can do more, but a higher current can brown the board out on a USB port that cannot feed it, and the chip keeps what it was told even through an erase. The stock watch battery is 400 mAh, so pick one that suits yours. Until you pick one the watch charges at 200 mA, the chip default, and it goes back to that after any crash or brownout. Never choose more mA than your battery's mAh: faster charging warms the battery.
- **Desk mode (on by default)**: Settings > Desk. A TamaPoke that stays plugged in and untouched for 90 seconds shows the standby clock, as always. To keep the pet in view instead, switch *Standby clock* off in Settings: from 6:00 to 20:00 it stays in view with no buttons, on a gentler screen that moves a few pixels every minute so nothing burns in; a touch brings the buttons back. Nothing pops up by itself and a move to learn waits, so it does not distract a class. Nobody has to walk: a game counts as 500 steps, a meal or brushed teeth as 150 and a bath as 300, up to 10,000 a day, so they move the gyms, the routes and the step missions on like real steps. Switch desk mode off on the same page.
- **Turn screen**: the same Desk page turns the picture 0, 90, 180 or 270 degrees for a stand that needs the cable on another side. Touch and the tilt games turn with it. The watch is not square, so it only turns upside down.
- **Class mode**: Settings > Class, for a device that children share. No sound at all (not even the alarm, which still shows), and the settings and letting a pet go are locked behind four digits the teacher picks. The same four turn it off; the code is never part of a backup. Forgot it? The installer has an **Unlock class mode** button (or type `CLASS OFF` on the serial console).
- **Playing tires it less**: a game costs 2 to 6 energy however good the round, a Stadium event 8, a dig 5, a park walk 3, and being awake tires it half as fast. Asleep by day, food, joy and hygiene go down slowly (about 6, 4 and 4 points an hour) at any care pace. A move waiting for an answer is saved across a restart.
- **Evolution: Automatic or Ask me**: Settings > Mode. Automatic (the default) is how it always was: a creature evolves by itself when its time comes. With Ask me it waits and shows "Evolve? / Keep form" instead; keep asks again half an hour later, so one stray tap cannot hold a creature back for good. Eevee still picks its branch as before.
- **Quiet when idle (on by default)**: Settings > Volume. Nothing beeps by itself (hunger warnings and the like), day or night, unless you touched it in the last minute; a game or battle in use is not affected, and the alarm and the bedtime reminder still ring. Switch it off to get the daytime warnings back. Between 21:00 and 07:00 it was already silent this way.
- **Every game cheers it up**: playing any game, even badly, fills the joy ring a little, and a better round fills it more; the Stadium gives joy for silver and bronze too, not only gold.

## Screens

All shots are the 2.06 watch layout (410x502 glass), rendered headlessly by the
emulator with the real animated sprites and the Backgrounds pack from the SD card, so they are what the
hardware draws. The ball uses the same screens on its round 466x466 panel.

### The Fun Pack

| The road to the gym | The leader challenges you | Your steps |
|---|---|---|
| <img src="docs/funpack/screens/dial.png" width="240"> | <img src="docs/funpack/screens/card.png" width="240"> | <img src="docs/funpack/screens/steps.png" width="240"> |

| Everything in the bath | 6 missions a day | A weekly story |
|---|---|---|
| <img src="docs/funpack/screens/bath.png" width="240"> | <img src="docs/funpack/screens/missions.png" width="240"> | <img src="docs/funpack/screens/quest.png" width="240"> |

| 37 games in six categories | The Nursery | Try outfits on in the mirror |
|---|---|---|
| <img src="docs/funpack/screens/games.png" width="240"> | <img src="docs/funpack/screens/nursery.png" width="240"> | <img src="docs/funpack/screens/mirror.png" width="240"> |

| Real weather: rain | Snow from New York | Fog |
|---|---|---|
| <img src="docs/funpack/screens/rain.png" width="240"> | <img src="docs/funpack/screens/ny_snow.png" width="240"> | <img src="docs/funpack/screens/fog.png" width="240"> |

| A room of its own | The kitchen | The beach |
|---|---|---|
| <img src="docs/funpack/screens/room.png" width="240"> | <img src="docs/funpack/screens/kitchen.png" width="240"> | <img src="docs/funpack/screens/beach.png" width="240"> |

### Painted biomes (v1.71)

The seven landscapes are painted pictures now, animated (petals, leaves, fireflies, embers, snow, dust, birds) and dimmed at night. The first photo is the real 2.06 watch.

| <img src="docs/funpack/screens/watch_meadow.jpg" width="240"> | <img src="docs/screens/biome_beach_day.png" width="240"> | <img src="docs/screens/biome_forest_day.png" width="240"> |
|---|---|---|
| **Meadow, on the watch** | **Beach** | **Forest** |
| <img src="docs/screens/biome_volcano_day.png" width="240"> | <img src="docs/screens/biome_mountain_day.png" width="240"> | <img src="docs/screens/biome_snow_day.png" width="240"> |
| **Volcano** | **Mountain** | **Snow** |

| <img src="docs/screens/biome_graveyard_day.png" width="240"> |
|---|
| **Graveyard** |

In the emulator the creature is drawn with the built-in sprite; on the ball it is the
animated one from the microSD.

### Starting out

| Pick a region | ...then its starter | Johto's three |
|---|---|---|
| <img src="docs/screens/region.png" width="240"> | <img src="docs/screens/starter.png" width="240"> | <img src="docs/screens/starterj.png" width="240"> |

A new game asks which region you are playing before it asks which creature you
want. The choice sets both: you pick from that region's three starters, and it
becomes where your eggs come from afterwards (changeable later on the egg's
region pill). Existing saves never see this screen -- it only appears when the
Pokedex is empty.

### Raising one

| Your creature | Its egg | Moves it knows |
|---|---|---|
| <img src="docs/screens/main.png" width="240"> | <img src="docs/screens/egg.png" width="240"> | <img src="docs/screens/moves.png" width="240"> |

The egg carries a **region pill** — pick whether it hatches from Kanto, Johto,
Hoenn or all three. Switching keeps the rarity it was granted and remembers each
region's answer, so it cannot be flipped to farm a legendary.

**Steps.** The board's QMI8658 accelerometer counts your steps (`steps.cpp`, in
any orientation, screen on or off, read about 60 times a second in the background)
and the home screen shows today's total on a plate curved along the left edge. Tap it
for the steps panel. Today's count resets at midnight; the 7-day history, the lifetime
total, the adventure route and the road to the gym carry on, and all of them are saved,
every 20 steps, so unplugging the ball loses at most 19. A counted walk of 100 steps gave 105, and it
counts nothing while the ball lies still.

### Day, dusk, night

| Day | Sunset | Night | Steps |
|---|---|---|---|
| <img src="docs/screens/sky_day.png" width="180"> | <img src="docs/screens/sky_sunset.png" width="180"> | <img src="docs/screens/sky_night.png" width="180"> | <img src="docs/screens/steps.png" width="180"> |

The sky follows the clock: a haloed sun and drifting clouds by day, a crescent
moon and twinkling stars at night. The last shot shows the step plate on the left
edge. The boot title card is `docs/screens/splash.png`.

### Battling

| The fight | Choosing a team | Winning |
|---|---|---|
| <img src="docs/screens/btlmenu.png" width="240"> | <img src="docs/screens/pick.png" width="240"> | <img src="docs/screens/win.png" width="240"> |

Turn- and move-based, with the real type chart, ailments and STAB. Real Game Boy
battle music plays throughout.

### Seven regions

| Pick a ladder | Johto's gyms | LAN battle |
|---|---|---|
| <img src="docs/screens/gympick.png" width="240"> | <img src="docs/screens/gymsj.png" width="240"> | <img src="docs/screens/lanready.png" width="240"> |

Kanto, Johto, Hoenn, Sinnoh, Unova, Kalos and Alola each have eight leaders, an Elite 4
and a champion, on easy and hard. A new leader takes real walking: 10 000 steps to the
first, 2 000 more for each one after, and a week between new badges. **Settings > Walking**
can shorten the walk to half, a quarter or none, and switch the week off. Rematches and the
hard ladder are always open. Kanto, Johto, Hoenn and Sinnoh are the games' own teams, checked
against the pokecrystal, pokeemerald and pokeplatinum disassemblies -- **0
differences across all 39 trainers**, re-checkable with
`tools/verify_rosters.py`.

**Unova, Kalos and Alola are the exceptions and say so.** pret has no disassembly for
them, so those ladders are written from knowledge rather than from the game's own tables
(Alola has no gyms, so its slots are trial captains and kahunas);
`verify_rosters.py` prints Unova as NOT VERIFIED rather than letting a clean run
imply otherwise. It follows Black 2 / White 2, which unlike Black/White has no
version- or starter-dependent leaders.

Sinnoh follows **Platinum**, where Fantina is the *third* gym rather than
Diamond/Pearl's fifth; the level ramp only runs 14/22/26/32/37/41/44/50 that
way. Same reasoning that makes Hoenn Emerald throughout.

### Collecting

| Pick a region | Kanto | Johto |
|---|---|---|
| <img src="docs/screens/dexpick.png" width="240"> | <img src="docs/screens/gallery.png" width="240"> | <img src="docs/screens/gallery2.png" width="240"> |

| Trainer card | Johto badges | The box |
|---|---|---|
| <img src="docs/screens/player.png" width="240"> | <img src="docs/screens/player2.png" width="240"> | <img src="docs/screens/box.png" width="240"> |

### Settings

Tap the name, then **Settings**. It is swipeable pages (Time, Volume, Brightness, Language, ... Desk, Class, About); swipe
left/right to move between them, and the dots show where you are. Only the clock
needs **OK** to apply; sound, brightness and language take effect the moment you
touch them.

| Time | Volume | Brightness |
|---|---|---|
| <img src="docs/screens/set_time.png" width="240"> | <img src="docs/screens/set_volume.png" width="240"> | <img src="docs/screens/set_bright.png" width="240"> |
| Set the hour and minute | Sound on/off, a draggable 0–100 volume slider, and a TEST beep at the chosen level | Screen brightness 1–10; sleep and idle dimming only ever go below it |

| Language | Chinese UI | |
|---|---|---|
| <img src="docs/screens/set_lang.png" width="240"> | <img src="docs/screens/set_lang_zh.png" width="240"> | The About page shows the firmware version |

## 📖 More

- **[Game manual](docs/GAME-MANUAL.md)**: every rule and number (stats, coins, eggs, evolution, battles).
- **[For developers](docs/DEVELOPERS.md)**: building from source, the emulator, sprites, serial console.
- **[Roadmap](ROADMAP.md)**: what is next.

> ### 🙏 Fork lineage
>
> TamaPoke was created by **Quique Tortosa** -- [**socquique/TamaPoke**](https://github.com/socquique/TamaPoke):
> the firmware, the sprite pipeline, the web installer, the whole thing. This repo builds on that work;
> if you like it, go **[star the original](https://github.com/socquique/TamaPoke)**.
> It also takes code from [**DylanPDao/TamaPoke**](https://github.com/DylanPDao/TamaPoke) by **Dylan Dao**.
> The 3.14 base is maintained by **Cheng Ren** -- [**crenberries428/TamaPoke**](https://github.com/crenberries428/TamaPoke).
> The Fun Pack is by **Salchi** ([botero50](https://github.com/botero50)). MIT, on the same terms as all of the above.


## Credits

Original project: [socquique/TamaPoke](https://github.com/socquique/TamaPoke) by
Quique Tortosa. Code also taken from the fork
[DylanPDao/TamaPoke](https://github.com/DylanPDao/TamaPoke) by Dylan Dao.
UI font: Fredoka (SIL OFL 1.1). Cries, avatars and battle backdrops: made for this project.
All sprites: [PMD SpriteCollab](https://github.com/PMDCollab/SpriteCollab)
(community, CC BY-NC). Base stats: [PokéAPI](https://pokeapi.co). Pokémon is a ™ of
Nintendo / Game Freak / The Pokémon Company. Non-commercial, personal-use project.
Standby clock and self-care on USB follow ideas from the fork
[Mu-Muu/TamaPoke](https://github.com/Mu-Muu/TamaPoke) (MIT). Full list in [`CREDITS.md`](CREDITS.md).

## License

- **Source code** (firmware + tooling): **[MIT](LICENSE)** — © Cheng Ren, and
  © Quique Tortosa for the original TamaPoke.
- **Sprites & names**: © Nintendo / Game Freak / The Pokémon Company; pixel art
  from [PMD SpriteCollab](https://github.com/PMDCollab/SpriteCollab) (CC BY-NC 4.0).
  **Non-commercial use only.**
- **3D-printed case**: remix of *"Pokeball"* by **yoyothechicken**
  ([MakerWorld #839922](https://makerworld.com/es/models/839922-pokeball)),
  licensed **CC BY-NC-SA**, and shared here under the same terms.

This is an unofficial fan project, not affiliated with or endorsed by Nintendo, Game Freak,
Creatures or The Pokémon Company. It is free, has no ads or donations, and is made for fun.
Pokémon names and creatures belong to their owners.

**Rights holders:** if you own something shown or distributed here and want it removed, open an
issue at <https://github.com/botero50/TamaPoke/issues> titled "Takedown" saying what and where.
It will be taken down promptly, without argument.

