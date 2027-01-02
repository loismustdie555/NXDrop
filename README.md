<p align="center"><img src="media/banner.png" alt="NXDrop: files, games and saves for the Nintendo Switch" width="100%"></p>

<p align="center">
Copy files between your PC and your Nintendo Switch, over a USB cable or over Wi-Fi.<br>
Install title files, always with a question first. Back up and restore the saves of any game.<br>
<b>No more taking the SD card out.</b>
</p>

<p align="center"><a href="../../releases/latest"><b>Download</b></a> · <a href="#install"><b>Install</b></a> · <a href="#use"><b>Use</b></a> · <a href="#help-wanted"><b>Help wanted</b></a> · <a href="#report-a-bug"><b>Report a bug</b></a> · <a href="#credits"><b>Credits</b></a></p>

> [!CAUTION]
> **I do not condone or support piracy in any form. I will not help with any errors or issues that occur due to piracy.**
>
> **NXDrop is not for piracy. Never share games or game backups: not online, not with friends, not even once.**
> Backups are only for games that you bought legally yourself, and only for you alone. [The rules](#your-own-games-only-never-share)

> [!IMPORTANT]
> NXDrop is homebrew: it needs a Nintendo Switch that already runs [Atmosphère](https://github.com/Atmosphere-NX/Atmosphere). It contains no games and no firmware, and there is no help here with getting any. Install only what you made yourself or what comes from your own legally acquired copies.
>
> This is a free, unofficial fan project. It is not affiliated with, endorsed or sponsored by Nintendo.

| <img src="media/usb.png" alt="USB Transfer: the console, the cable and the PC"> | <img src="media/wifi.png" alt="Wi-Fi Transfer: an address for the browser"> | <img src="media/browser.png" alt="The page in the browser with the files on the SD card"> |
|:---:|:---:|:---:|
| **USB** | **Wi-Fi** | **In the browser** |
| <img src="media/install.png" alt="The question before a title is installed"> | <img src="media/saves.png" alt="Game Saves: the list of saves with Back Up All"> | <img src="media/files.png" alt="Files: copy, move, rename and delete on the console"> |
| **Asks before installing** | **Saves** | **Files, in the dark theme** |
| <img src="media/games.png" alt="Back Up Games: the game card in the slot and the installed games"> | <img src="media/game-file.png" alt="What goes into the backup: game, update, add-ons, and NSP or XCI"> | <img src="media/language.png" alt="The same box in Japanese"> |
| **Back up your own games** | **With update and DLC** | **13 languages** |
| <img src="media/drive.png" alt="Files: two USB drives above the folders of the SD card"> | <img src="media/drive-games.png" alt="A game backup that goes to a USB stick"> | <img src="media/drive-saves.png" alt="The question where a backup of saves goes: SD card or a USB drive"> |
| **USB sticks and hard disks** | **Game backups straight onto them** | **Saves, too** |

## What it does

| Part | What you get |
|---|---|
| **USB** | The console appears in Windows File Explorer like a phone. Nothing to install on the PC |
| **Wi-Fi** | Open the address from the screen in any browser, on a PC or a phone. Folders download as a ZIP. Back and Forward work |
| **Installing** | NSP, NSZ, XCI and XCZ. Checked while they arrive, and nothing is installed without your yes. Nothing starts by itself afterwards |
| **Saves** | Back up one or all, restore, and swap them with a second console or an emulator. Before a save is replaced, the old one is backed up |
| **Game backups** | A private NSP or XCI backup of a game you own: from the game card in the slot, or installed. Its update and add-ons (DLC) go into the same file unless you untick them. [For you alone, never to share](#your-own-games-only-never-share) |
| **Files** | Copy, move, rename and delete on the console itself. System folders are protected |
| **USB drives** | A stick or hard disk at the dock, or with a USB-C adapter at the console itself: install from it, copy in both directions, back up games and saves onto it |
| **Nintendo's servers** | One button adds them to Atmosphère's block list, and NXDrop checks that it worked |
| **Updates** | NXDrop looks for a new version, asks, and updates itself. The version before stays on the SD card, to go back to |
| **Languages** | 13, taken from the console by itself |

## Install

1. Download **`NXDrop.nro`** from [Releases](../../releases/latest).
2. Copy it into the folder **`switch`** on the SD card.
3. Open the Homebrew Menu and start **NXDrop**.

### Updating, and going back
| You want to | Do this |
|---|---|
| **update** | say **Update** when NXDrop asks. Or look yourself: **About > Check for Updates**. Copying a new `NXDrop.nro` over the old one works, too |
| **go back to the version before** | **About > Go Back**. Settings, saves and backups stay as they are |
| go back when **NXDrop doesn't open any more** | in the Homebrew Menu, open the folder **NXDrop Versions** and start the older one. It offers to take its place again |
| not be asked | **Settings > Look for Updates: Off** |

NXDrop looks once a day, and only if the console is on Wi-Fi already. It asks nobody but GitHub, sends nothing about you or the console except what every download shows (your internet address and the version of NXDrop), and replaces nothing without your yes. Versions before 0.3.7 can't do this yet: update them by hand once.

## Use

**With the cable**
1. Open NXDrop and connect the console to the PC. Some cables can only charge.
2. In File Explorer, open **Nintendo Switch**. There are three drives:

| Drive | What it is for |
|---|---|
| **SD Card** | all your files |
| **Install Games** | drop a title file here: it goes straight into the console, and the console asks first |
| **Game Saves** | every save as a ZIP file. Drop one here, and the console asks who gets it |

**Over Wi-Fi**
1. Open the page **Wi-Fi Transfer** on the console.
2. Open the address you see there in a browser on the same Wi-Fi, or scan the code with a phone.
3. Say **Allow** on the console. Both show the same number.

**With a USB stick or hard disk**
1. Plug it into the dock, or into the console with a USB-C adapter (OTG). It must be formatted as exFAT, FAT32, NTFS or EXT.
2. It shows up at the top of **Files** by itself, and on the page in the browser. Open it with A.
3. Before you pull it out: **Files**, **X**, **Eject**.

| You want to | Do this |
|---|---|
| **install from it** | open the file in **Files**. Nothing is copied to the SD card first, and the file stays on the drive |
| **copy or move files** | **X > Copy** or **Move**, go to the other place, **X** again |
| **back up a game onto it** | **Back Up Games**, and there **Goes to** |
| **back up saves onto it** | **Back Up** asks where. Backups on the drive can be restored like all others |

FAT32 can't hold files over 4 GB: for games, exFAT is better. The console has one port, so the PC cable and a drive can't be used at the same time. Wi-Fi works with both.

**Back up a game you own**
1. Put in your game card, or install your game. Open the page **Back Up Games** and choose it.
2. Everything is ticked: the game, its update and its add-ons. Untick what you don't want, then **Back Up**.
3. The backup is in `switch/NXDrop/Games` on the SD card. Copy it to your PC with the cable or over Wi-Fi. On a USB drive it is in `NXDrop/Games`.

| What you may see | Why |
|---|---|
| only XCI to choose | the game comes from a game card, so its backup stays one |
| "Bought for this console only" | the licence of a shop purchase belongs to this console, and NXDrop leaves it there. Such a game can't be backed up |

### Your own games only. Never share.

> [!CAUTION]
> **Back up only games that you bought legally yourself:** your own game cards and your own purchases. Not borrowed, not rented, not downloaded from somewhere.
>
> **A backup is for you alone. Never share it, with anyone, in any way, not even once.** Don't upload it, send it, sell it, trade it or give it away. If you sell or give away the game, delete its backup.
>
> **I do not condone or support piracy in any form. I will not help with any errors or issues that occur due to piracy.** Passing on copies of games is against the law, and NXDrop is not made for it. In some countries even a private backup is not allowed: knowing the law where you live is up to you.

**Delete after installing** means the copy on the SD card. NXDrop can't delete anything on your PC.

> [!WARNING]
> **Going online with a modified console can get it banned by Nintendo.** Before you connect it to Wi-Fi: turn on flight mode, open **Wi-Fi Transfer > Nintendo's Servers** and choose **Block**. The block works only while Atmosphère is running, so never start the console without it while it knows your Wi-Fi. No one can promise that a ban will never happen.

## Help wanted

NXDrop runs on a Switch Lite with firmware 22.1.0 and Atmosphère 1.11.1. USB, Wi-Fi, installing, restoring saves, backing up games (installed ones and a game card), a USB drive and going back to the version before work there. **Some things could not be tried out yet. If you can, please [tell me how it went](../../issues/new?template=test.yml), also when it just works:**

| What | You need |
|---|---|
| **Saves between the Switch and an emulator,** with the small Windows program `NXDrop Saves` | a Windows PC with an emulator that has a save of the same game |
| **Updating** (going back works on the Switch Lite, the update itself was only tried in an emulator) | 0.3.7 or newer, and a newer version on this page. Did the update work? |
| **More USB drives, and the dock** (new in 0.3.8) | a USB stick or hard disk, and a dock or a USB-C adapter. It works on the Switch Lite, which can't use a dock. Which drive, which format, dock or adapter? Start with one that holds nothing important |
| **Saves from console to console** | two modified consoles |
| **Game backups on other models and firmware** | a modified console that isn't a Switch Lite with 22.1.0, and a game you own. Does your backup install again on your console? Only tell me how it went, **never send the backup** |
| **Translations** | to speak one of the languages well. They were written by Claude, and no native speaker has read them. [How to correct one](#languages) |

Please start with a save that doesn't matter to you. Other models and firmware versions are welcome, too.

### NXDrop Saves for Windows (not tested on a real PC yet)
1. Download **`NXDrop-Saves-for-Windows.zip`** from [Releases](../../releases/latest) and unpack it.
2. Open NXDrop on the Switch and connect the cable. Close the emulator.
3. Start `NXDrop Saves.exe`. On the left are the saves of the Switch, on the right those of the emulator. Tick one and click the arrow.

Windows may warn you, because the program isn't signed: **More info > Run anyway**. If you would rather not, you can build it yourself with a double click on [`pc/build.cmd`](pc/build.cmd), with nothing to install. Every save that is replaced is backed up first (**Show Backups**).

## Report a bug

Every report helps, also a short one. You need no knowledge of programming.

1. Connect the console to the PC with the cable, or open **Wi-Fi Transfer**.
2. Copy the folder **`switch/NXDrop/logs`** from the SD card to the PC.
3. [Open a bug report](../../issues/new?template=bug.yml), answer the questions and drag the files into it.

| When | Also send |
|---|---|
| after an error screen of the console | the newest file in `atmosphere/crash_reports` |
| a fault in `NXDrop Saves` on the PC | its button **Something went wrong?** opens the folder |

The logs hold version, console, settings and the names of copied files. They hold no saves, no games and no names of users. Nothing is ever sent by itself. Reports are public, so have a look at the files first.

> [!CAUTION]
> **I do not condone or support piracy in any form. I will not help with any errors or issues that occur due to piracy.**
>
> Reports about pirated games and questions about getting games are closed without an answer. **Never attach** games, title files, backups or keys.

## Languages

English, German, Spanish, French, Italian, Dutch, Portuguese (Portugal and Brazil), Russian, Japanese, Korean, Chinese (simplified and traditional). NXDrop takes the language of the console; **Settings > Language** chooses another one.

**Something sounds wrong?** [Tell me here](../../issues/new?template=translation.yml), or correct it yourself:
1. Open the file in [`romfs/lang`](romfs/lang), for example `de.json`. On the left is the English text, on the right the translation. Change only the right side.
2. `{}` or `{1}` stands for a name or a number and must stay. `a|b` are the forms for one and for several.

## Building

[docs/BUILDING.md](docs/BUILDING.md) tells how to build and test it, [docs/HOW-IT-WORKS.md](docs/HOW-IT-WORKS.md) how it works inside.

## Credits

Made by **[Loismustdie555](https://github.com/Loismustdie555)** (LMD555) with [Claude](https://claude.com) (Anthropic).

**NXDrop would not exist without the people below.** Every name is a link: have a look at what else they make, and give their projects a star.

| Who | What NXDrop owes them |
|---|---|
| [ankushKun](https://github.com/ankushKun), [3dsDL](https://github.com/ankushKun/3dsDL) | the model for how it should feel. If you have a 3DS, try it: it is the easiest way to the files on its SD card |
| [Atmosphère-NX](https://github.com/Atmosphere-NX/Atmosphere) and liamwhite, [ppkantorski](https://github.com/ppkantorski/sys-haze), masagrator | how a Switch talks to Windows over USB |
| [J-D-K, JKSV](https://github.com/J-D-K/JKSV) and [BernardoGiordano, Checkpoint](https://github.com/BernardoGiordano/Checkpoint) | how saves work |
| [NH Discord Server, Switch Guide](https://github.com/nh-server/switch-guide) and [90DNS](https://gitlab.com/a/90dns) | which servers to block |
| [nicoboss and blawar, nsz](https://github.com/nicoboss/nsz) | the formats NSZ and XCZ |
| [DarkMatterCore](https://github.com/DarkMatterCore/libusbhsfs), [XorTroll](https://github.com/XorTroll) and [Rhys Koedijk](https://github.com/rhyskoedijk), libusbhsfs | USB drives: all of it, from the port to the files |
| [switchbrew](https://github.com/switchbrew/libnx) and [devkitPro](https://devkitpro.org) | everything that homebrew on the Switch stands on |

All the others, and what exactly comes from whom: **[CREDITS.md](CREDITS.md)**.

## Licence

[GNU GPL version 2](LICENSE). Parts by others: [THIRD-PARTY.md](THIRD-PARTY.md), their licences: [THIRD-PARTY-LICENCES.txt](THIRD-PARTY-LICENCES.txt).

Nothing here is for sale, and nothing ever will be. NXDrop comes without any warranty: make backups of what matters to you. All names and trademarks belong to their owners.
