# Provenance

## Game input (not in this repository)

- TMNT3, GameCube `G3QEA4`, SHA-256 of `main.dol`: `9c78cee8e5a13636738e79abf660579620092901ac26392e00fb4e42ae60360f`

`build.py` checks the game ID and `main.dol` before it uses a disc.

## Finished programs, version 0.1.4

| System | File | SHA-256 |
| :--- | :--- | :--- |
| Linux x86-64 | `tmnt3-g3qea4-linux-x86_64.run` | `67099de2415a48bdf4acf5855016e268ceab5d4e117691dcf46680e8c82c686a` |
| Windows x64 | `tmnt3-g3qea4-windows-x86_64.exe` | `1d9433fe298a75d366f84942c0493752952ef137ebdbf3cf94435dd6e4d54a5d` |
| Android arm64 | `tmnt3-g3qea4-android-arm64.apk` | `25154583f0edcac9ff998abffec6e38d9c9b219af45d6d40492d1b1dbee4cc41` |

These record how the programs were made. They don't say how far the game has been played.

## Parts fetched when building

| Part | Source | Revision |
| :--- | :--- | :--- |
| Host | https://github.com/thebabyhippo303/Kami-No-Shinden | `5edcd97a8040bb4d02544514998df20b15785244` |
| Renderer | https://github.com/thebabyhippo303/eye-of-providence | `v0.1.23` |
| Lifter | https://github.com/thebabyhippo303/Nimbus-Lifter | `66c75eb4c045be1be1324e05ce33ac24fa9ce8c0` |
| SDL 3.4.10 | https://github.com/libsdl-org/SDL | `12b34280415ec8418c864408b93d008a20a6530687ee613d60bfbd20411f2785` (archive SHA-256) |

## Third-party files in this repository

| File | What it is | License |
| :--- | :--- | :--- |
| `launcher/src/stb_truetype.h` | Font drawing, by Sean Barrett | MIT or Unlicense |
| `launcher/src/tnrp_fonts.inc` | The Lato font, by Łukasz Dziedzic | OFL-1.1 |
| `launcher/import/src/launcher/vendor/zstd` | zstd, for compressed discs and the program's own package, by Meta Platforms, Inc. and affiliates | BSD-3-Clause |
| `launcher/import/src/launcher/vendor/lzma` | LZMA SDK, for 7z archives and compressed discs, by Igor Pavlov | LZMA-SDK-9.22 |
| `launcher/import/src/launcher/vendor/bzip2` | bzip2, for compressed discs, by Julian R Seward | bzip2-1.0.6 |
| `launcher/import/src/third_party/unrar` | UnRAR 7.3.2, opens RAR archives. It may not be used to make a RAR archiver, by Alexander Roshal | LicenseRef-UnRAR |

The icons are drawn by a program from the game's name and code. They contain no game art.
