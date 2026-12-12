Squadala! for Linux and Steam Deck - online co-op: play Ocarina of Time together, each player on their own PC with their own copy of the game.
EXPERIMENTAL: not yet tested on a real Linux PC or Steam Deck. Please tell us what happens: /bugreport on the Squadala! Discord (https://discord.gg/GwtRKAqng5) with the zip from bash start-squadala.sh --logs.
This folder: start-squadala.sh (start here), collect-logs.sh (logs for a bug report), Tools (this README, revert.sh and the Character Select files: run them on purpose) and "Squadala files" (everything else: the game, your saves and settings; no need to open it).
1. Unzip this folder to a place of your own, such as ~/Squadala (not a temporary folder).
2. Open a terminal in that folder and type:  bash start-squadala.sh
   The first time it asks for your game file (drag your .nup into the terminal and press Enter) and builds the game
   from it: 15 to 60 minutes, about 60 GB free, once. After that it starts in seconds, also from the "Squadala"
   entry it adds to your applications menu.
3. In the game: Host or Join in the menu (Multiplayer). Host gives you a code to send your friends; Join takes a friend's code.
Always start with "bash start-squadala.sh", never the longshot program in "Squadala files/data/game": you do not need your own Longshot build (the kit builds its own game, with co-op inside), and a game started by hand has no co-op or only part of it. Restart in the game's menu goes through start-squadala.sh too: the terminal shows the start's steps again and the game comes back.
Steam Deck: do steps 1 and 2 in Desktop Mode (Konsole). Then in Steam: Games > "Add a Non-Steam Game to My Library" > Squadala.
   In Game Mode, Steam + X opens the keyboard for chat and codes.
It updates itself (bash Tools/revert.sh goes back); every player needs the same version, on Linux or Windows. Needs a 64-bit PC with Vulkan 1.3 graphics.
NPC characters (Saria, Sheik and over a hundred more, on the - menu's Characters page): at the first start press y to download them, n to skip. Later: bash Tools/reinstall-character-select.sh (or n at a start, on the NPC characters line) gets them; bash Tools/uninstall-character-select.sh takes Snail's mod out.
Which Longshot version? None to download: the kit downloads and builds the Longshot it needs, with co-op inside. A Longshot you have yourself, of any version, does not matter.
Something wrong? The terminal says what to do. Others only names, no Link? bash start-squadala.sh --pack makes the puppet pack again. NVIDIA RTX card? bash start-squadala.sh --dlss builds the game with DLSS (asks for NVIDIA's license once). AMD Radeon card? bash start-squadala.sh --fsr4 builds it with FSR 4. More help: "Squadala files/data/docs/SETUP-LINUX.md". Logs for a bug report: bash collect-logs.sh (or bash start-squadala.sh --logs). Problem reports (masked; sent to the Squadala! team after a game with a problem unless you said no): bash start-squadala.sh --problem-reports send, nosend, on or off. After a sent crash report a small window asks what happened (optional; --problem-reports note-off stops it).
Nothing of the game is in this kit, and nothing of yours leaves your PC except the co-op traffic while you play and, unless you said no at the first start, the masked problem reports after a game with a problem (--problem-reports off stops them). Nothing goes to Longshot.
Licence: GPL-3.0 ("Squadala files/data/licenses/"). The source: "Squadala files/data/licenses/SOURCE.txt".
