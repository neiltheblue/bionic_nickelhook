# bionic_nickelhook

A lightweight NickelHook mod for Kobo eReaders (tested on Kobo Libra Colour, firmware 6.1 / Qt 6) that automatically applies Bionic Reading typography (`<span style="font-weight:bold">` word-prefix emphasis) to sideloaded and Google Drive `.epub` books.

## Features

- **Automatic In-Place Transformation:** Hooks read-only file-open calls (`QFile::open`, `open`, `open64`, `openat64`, `fopen`) in `libnickel.so` and `librmsdk.so` for `.epub` files under `/mnt/onboard/`.
- **Fast RAM Staging:** Builds the transformed `.epub` archive in `/tmp/` (RAM) with uncompressed (`STORE`) entries before writing once to flash, keeping initial book opens fast.
- **Zero Overhead on Re-Opens:** Stamps `META-INF/bionickobo.done` inside processed archives so subsequent page turns and book opens incur zero processing delay.
- **Automatic Backups & NickelMenu Toggle:** Saves untouched originals in `/mnt/onboard/.adds/bionickobo/backups/` and includes a NickelMenu script to check status, toggle Bionic Reading On/Off, and automatically restore original `.epub` files when switched Off.

## Requirements

- A Kobo eReader running firmware 6.x (Qt 6) with NickelMenu installed
- Docker on your Linux build machine (uses `ghcr.io/nicoverbruggen/kobuild:nickel-qt6`)

## Supported Devices

Compatible with all Kobo eReaders running firmware 5.x or 6.x (Qt 6):
- Kobo Libra Colour (tested)
- Kobo Clara Colour
- Kobo Clara BW
- Kobo Elipsa 2E
- Kobo Sage
- Kobo Libra 2
- Kobo Clara 2E

*(Older firmware 4.x / Qt 5 devices such as the Kobo Clara HD, Libra H2O, Forma, and Aura series are not supported by the Qt 6 build.)*

## Quick Install (Pre-built Release)

Connect your Kobo via USB, tap **Connect**, and run:
```bash
curl -fsSL https://githubusercontent.com/neiltheblue/bionic_nickelhook/master/install.sh | bash
```

Or install manually:

1. Download `Kobo.tgz` from the [Releases](https://github.com) page.
2. Copy `Kobo.tgz` into `.kobo/` on your Kobo via USB, safely eject, and let it reboot.

## Build & Deploy

1. Clone this repository with submodules:
   git clone --recursive https://github.com/neiltheblue/bionic_nickelhook.git
   cd bionic_nickelhook
2. Run the deploy script, then connect your Kobo via USB and tap **Connect**:
   ./deploy.sh
   The script compiles `libbionickobo.so` inside Docker, packages `Kobo.tgz`, copies it to `/media/$USER/KOBOeReader/.kobo/Kobo.tgz`, and safely unmounts the device. Unplug your Kobo to apply the update.

## Optional: NickelMenu On/Off Toggle

1. Copy `nickelmenu/toggle.sh` to your Kobo at `/mnt/onboard/.adds/bionickobo/toggle.sh`.
2. Add these two lines to `/mnt/onboard/.adds/nm/config`:
   menu_item :main :Bionic Status :cmd_output :1000 :/bin/sh /mnt/onboard/.adds/bionickobo/toggle.sh status
   menu_item :main :Bionic Toggle (On/Off) :cmd_output :1500 :/bin/sh /mnt/onboard/.adds/bionickobo/toggle.sh
   Tapping **Bionic Toggle (On/Off)** disables formatting for newly opened books and automatically restores all previously modified `.epub` files from `.adds/bionickobo/backups/`.

## Configuration

To adjust the proportion of each word bolded, edit `bionicPrefixLen()` in `src/bionickobo.cc` (default: `1` character for 1–3 letter words, `2` characters for 4–5 letter words, and `ceil(length * 0.45)` for longer words) and re-run `./deploy.sh`.

## Uninstall

Create an empty file or directory at `/mnt/onboard/.adds/bionickobo/uninstall` and reboot your Kobo. NickelHook will automatically remove `libbionickobo.so`.
