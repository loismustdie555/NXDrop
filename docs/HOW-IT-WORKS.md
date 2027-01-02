# How NXDrop works
For those who want to know exactly. To use it, the [front page](../README.md) is enough.

## What keeps your files safe
- A large file has the name `.nxdrop.part` until it is complete; cancelled or cut off, it disappears.
- Copied files are read again when nothing else is going on and compared with what arrived (CRC32).
- An existing file is never overwritten without the PC deleting it first (File Explorer asks before that).
- `Nintendo` and `emuMMC` with everything in them, and the folders `atmosphere`, `bootloader`, `switch`, `config` themselves, can't be deleted, moved or renamed while "Protect System Folders" is on. What is inside the last four can be changed.
- Titles: every part, unpacked if it was compressed, is compared with its SHA-256 check sum before anything changes. System titles, damaged files, titles that need a newer system and older versions than the installed one are refused, with the reason on the screen. Unfinished parts are removed, also after an empty battery (at the next start).

- Deleting a file after installing means the copy on this SD card. The console has no way to delete anything on the PC.
- Saves: a restored save is read again and compared. Before anything is replaced, the save that is there gets a backup of its own ("before restoring", the newest five are kept), and if anything goes wrong it is put back. That holds for an empty battery too: NXDrop offers it at the next start.

## Saves
Backups lie in `switch/NXDrop/Saves/<game> [title id]/<user>, <date>.zip`: ordinary ZIP files with the save's files, and a few lines about the game in the file's comment.

**Any game, any version.** NXDrop has no list of games and knows no version. It takes a save as what the console says it is: a small file system with a fixed size. That is why it has to do three things that are easily forgotten:
| Rule | What happens otherwise |
|---|---|
| Changes count only after a commit, and the journal between two commits is small | large saves break off in the middle |
| A save has a fixed size; a newer version of a game may write a larger one | "no space". NXDrop enlarges the save on the console first |
| Since firmware 21 a game can store its names packed (byte 0x3215 of its control data) | garbage instead of names, and tools that sort by name can hang |

**From console to console.** On both: Game Saves, Send or Receive. One sends, one receives. Both show the same four-digit number, and the sender has to say yes. The receiver chooses all or some, and for which user.
| Way | Needs |
|---|---|
| Local Wireless | no router. The same way in which games find each other |
| Same Wi-Fi | both in the same home network (UDP 28821, TCP 28830 to 28839) |
Everything sent is compared with a check sum. The connection itself is not encrypted: anybody in the same network could listen in. Saves are not secrets, but it is good to know.

**The same game on both?** The console's service for local wireless (`ldn`) keeps games apart: it asks the system which game the caller belongs to and lets only equal ones meet. NXDrop runs inside whatever game was held with R, so two consoles with different games could not meet. A caller that is no game gets the number 0, and two zeros may meet. NXDrop therefore opens the service in the name of a system module, which Atmosphere's kernel allows. After creating its network it reads back which number it got. If it is not 0, or if joining fails for this reason, both screens say plainly that both consoles must be started with the same game. Opening both through the Album always works.

**Emulators on a PC.** `pc/` holds "NXDrop Saves", a small window for Windows: on the left the saves on the connected Switch, on the right those of an emulator that is already on the PC, between them two arrows. NXDrop contains no emulator and doesn't say where to get one; it only touches saves. It makes a backup before it replaces anything and refuses while the emulator is open. Some emulators keep a list of their saves that only they may write: there the game must have saved once before. Without this window it works too: copy the ZIP file from "Game Saves" and unpack it into the emulator's save folder; a zipped save folder can be dropped on "Game Saves".

## Files over Wi-Fi
1. Open the page Wi-Fi Transfer. It starts by itself as soon as the console is on a Wi-Fi.
2. Open the address on the screen in any browser. Phones can scan the code instead. `nxdrop.local` works too, where PC and router let such names through. The browser's Back and Forward go through the folders; every folder has its own address behind the `#`.
3. Without the code the console asks: Don't Allow, Allow (until NXDrop is closed), Always Allow. Both show the same number.

| What | How |
|---|---|
| Who gets in | whoever has the code from the screen (80 bits, new at every start) or a yes on the console. "Always Allow" keeps a check sum of the browser's key in `devices.txt`; the page Wi-Fi Transfer forgets them. Three times no, and a device isn't asked about again |
| Other web pages | can't reach in through the browser: the address must be the console's own, every change needs a header that only NXDrop's page can add, the key is never handed to other pages |
| Files from the card | are offered for download; only pictures and videos are shown, in a closed-off frame |
| Not encrypted | inside a home network, as with 3dsDL or FTP. Don't use it in a hotel or café |

NXDrop never connects the console to a Wi-Fi. On the internet it contacts only GitHub, to look for a new version ([Updates](#updates)).

**Nintendo's servers.** The page shows whether they are blocked. NXDrop finds out by asking the console's own name service for twelve of Nintendo's names; that works in flight mode, too. "Block" adds the list of the NH Switch Guide to `atmosphere/hosts/sysmmc.txt` or `emummc.txt` (an existing file is kept as `.before-nxdrop`), has Atmosphere read it again, and checks. From firmware 23 on Atmosphere must be 1.12.1 or newer, otherwise newer system programs get around the list; NXDrop says so.

## USB drives
NXDrop reads and writes drives through libusbhsfs by DarkMatterCore. To the rest of the program a drive is a folder beside the SD card, so everything that works with files works with it, by the same rules.
| Question | Answer |
|---|---|
| Which drives? | sticks, hard disks and card readers, with FAT12, FAT16, FAT32, exFAT, NTFS or EXT2 to EXT4. Up to four at a time, or one with several parts |
| Installing | reads the file straight from the drive. Nothing is put on the SD card first, and the file on the drive stays |
| Moving to another drive | copies, reads both files once more and compares them (if "Check Copied Files" is on), and only then deletes the original. Any fault, and the original stays |
| Pulled out in the middle | whatever was going on stops and says so. A file that was half written has the name `.nxdrop.part`, and the next copy clears it away. Still, use **Eject**: only then is it certain that everything has been written |
| Too large for FAT32, too little room | NXDrop says so before it starts |
| NTFS drive of a Windows that is only asleep | isn't shown, so that the sleeping Windows loses nothing. Shut Windows down fully first: Restart, then switch it off |
| Over the PC cable? | the drives are not shown in File Explorer: the console's port takes one cable at a time. In the browser they are |
| Protected folders | that protection is for the SD card only. On a drive everything can be deleted |
| Where are backups? | games in `NXDrop/Games`, saves in `NXDrop/Saves` on the drive |

## Updates
| Step | What happens |
|---|---|
| Looking | Once a day at the start, if "Look for Updates" is on and the console is on Wi-Fi, or with the button under "About". NXDrop reads `releases/latest/download/SHA256SUMS.txt` from its page at GitHub: the address GitHub leads it to holds the number of the newest version, the file its check sum |
| Who is on the other side? | The connection is encrypted by the console's own service, which checks GitHub's certificate. Without a valid one nothing is taken (a wrong date on the console is the usual reason). Only encrypted addresses are followed |
| Downloading | into `switch/NXDrop/update.part`. Size, SHA-256 check sum and kind of file must fit; then it is read from the card once more |
| The exchange | Only then does the new file take the place of the old one, which takes a moment. Cut off, cancelled, card full, wrong file: the old NXDrop stays where it is |
| Keeping the old one | Every version that is opened makes a copy of itself, no matter how it came onto the card. As soon as there are two, both lie in `switch/NXDrop Versions`, where the Homebrew Menu shows them as a folder (a single one would look like a second NXDrop there, so it waits in `switch/NXDrop`). Older ones than these two are removed. Nothing else in the folder is touched |
| Going back | "Go Back" under "About" puts the kept copy in place. A copy that is opened from the folder itself asks whether it shall be used again. After going back NXDrop doesn't ask by itself about the version that was left, only about newer ones |

## The four kinds of file
| File | What it is | What NXDrop does |
|---|---|---|
| NSP | a title as the shop delivers it | installs it as it is |
| XCI | a copy of a game card | takes the title from the card's area "secure", leaves the card's system update out, and changes the mark "game card" at the start of each part to "download", because the system starts parts with the first mark only from a card |
| NSZ, XCZ | the same with compressed parts | unpacks them while they arrive. The result is byte for byte the original, proven by its check sum |
What is inside counts, not the file's ending. The changed mark means that the title's signature no longer fits. A console that insists on it refuses the title, and NXDrop says so. NXDrop changes nothing about that.

## Game backups
**Only from games you own, only for yourself, never to share.** [The rules](../README.md#your-own-games-only-never-share) are shown before the first backup, and nothing starts without a yes.

The page "Back Up Games" goes the other way: it copies the parts of a title as they lie on the console or on the game card in the slot, still encrypted, into one NSP or XCI file. What is in the game is never decrypted. NXDrop reads only the label at the start of each part, which says what the part is and which title it belongs to. The console makes the key for that label by itself; NXDrop never shows it and never saves it.
| Question | Answer |
|---|---|
| What is in it? | the game, its newest update and its add-ons, each with its description. Everything is ticked from the start |
| From a game card | the console's own list shows what is on the card in the slot, and NXDrop copies those parts unchanged. An update and add-ons that are installed go into the same file. The card's own certificate and Nintendo's system update on it are left out, so the file is not an image of the whole card |
| Licences | a ticket that is the same on every console goes into the file. A ticket for one console only doesn't: the system doesn't hand it out since version 5.0.0, and NXDrop doesn't go around that. Such titles are left out, with the reason on the screen |
| NSP or XCI? | both hold the same parts. The head of an XCI is made by NXDrop and has no signature by Nintendo: the file is there to be installed again, and no game card can be made from it |
| Why only XCI for some? | the parts on a game card have the mark "game card". As an NSP the system would refuse them. If the game was installed from a card file, each part got the mark "download" then; NXDrop sets it back, and the part is byte for byte the original again |
| Is the file good? | while it is written, the check sum of every part is compared with the part's name, which is made from it. Afterwards the file is read once more and compared, if "Check Copied Files" is on |
| A title was changed on the console | its check sum no longer fits, and NXDrop says so instead of making a file that nobody can install |
| Cancelled, card full, battery empty | nothing half stays behind |

## More about installing
If a file holds several titles, one question covers all of them. An update that is older than the installed one is left out.
