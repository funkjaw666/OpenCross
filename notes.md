Chrono Cross with a traditional level and EXP system, for [OpenCross](https://github.com/sp-hy/OpenCross). This is an early test build for feedback, not a finished release.

The leveling rules are engine code, so the download is a full `opencross.exe` (OpenCross 0.8.5 with the mod's rules and one small display fix added) plus a mod folder.

## Install

1. Back up your `opencross.exe` and your saves.
2. Download **ClassicLevels-test-1.zip** below and unzip everything into the folder that holds your `opencross.exe`. Let it replace the exe. The mod itself lands in `mods\ClassicLevels`.
3. Start `opencross.exe`. The mod is on, in Normal mode.

Settings: press Esc, open the **Mods** tab, then the **Engine features** page.
Do not use the **Update** tab. It installs the official exe, which has no levels.
To go back, restore your old `opencross.exe`, or turn the mod off in the Mods tab.

## How it works

- Enemies pay EXP equal to their max HP. Every character has its own level, 1 to 99. The next level costs 430 x level.
- A level-up gives the growth of one full star, so enemies and bosses are untouched. Grid slots open by level. Bosses still give stars for summons and story checks, but stars no longer grow anyone.
- Party members still alive get full EXP each. Knocked-out members and everyone on the bench get 75%.
- Modes: Story (200% EXP), Normal (100%), Hard (70%), plus an EXP rate setting. They only change how fast you level. OpenCross's own difficulty presets on the Cheats tab are separate and still work on top.
- Existing saves work: levels start at stars + 1. New Game+ keeps your levels.

## What to expect

These are estimates from the enemy tables, not played yet. Fighting every encounter once keeps you within a few levels of the original game on Normal, lets you fall behind it on Hard from the mid game on, and puts you well ahead on Story.

## Known gaps

- It was played by hand only through the opening. Automated test fights cover the bosses up to the end of Viper Manor.
- Not tested with Party Swap.
- Turn the cheat "Growth for everyone" off. With it the bench gets the full EXP instead of 75%.
- Going back to the official exe with a save made under the mod is untested. Keep your backup.

Feedback: the opencross-discussion channel on the Moogles & Mods Discord.
