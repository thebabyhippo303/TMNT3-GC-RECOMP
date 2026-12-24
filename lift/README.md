# Lift recipe

Each `profile.json` tells Nimbus Lifter how to translate a game, and `gx.json`, when it is here, says where the game's
graphics library is so drawing can go straight to the renderer. They hold addresses and settings only. `build.py`
uses them with your own disc; the C code that comes out goes to `work/` and stays there.
