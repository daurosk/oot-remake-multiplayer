// SPDX-License-Identifier: GPL-3.0-or-later
// One table per language, in the shape Longshot's own menu uses
// (gpu/vk/menu_i18n.h): {"English", "its text"}. Machine-made at first, so a
// speaker's correction is one line. The tab builds a few lines around a number
// or a name ("Hosting: 3 players", "Join Saria again"): those match by their
// ends (Around, below), as the menu's own lines with printf conversions do.
//
// Which strings hit which table: everything the module draws itself -- the
// tab's strip name, its rows, the help box, the gold line, the notes, the
// plain status lines of Host and Join, the title screen's prompt, the chat
// box's placeholder, the cheats panel's header, the player list's cells --
// goes through Tr() here. Texts Hookshot itself draws (the prompt strip's
// "Choose", "Tabs", "Close"; a toggle's Off and On; the invalidity of a
// table line) are looked up by Hookshot's own menu_i18n table first, since
// gpu/vk/vk_ui.h passes every string it draws through i18n::tr(). The lines
// this table does not know stay English.
#include "coop_i18n.h"
#include "coop_game_setting.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace CoopI18n {
namespace {

// ---------------------------------------------------------------------------
// Simplified Chinese.

constexpr Entry kzh_Hans[] = {
    // ---- The tab and its pages -------------------------------------------
    {"Multiplayer", "联机"},
    {"Host a game", "创建房间"},
    {"Join a game", "加入房间"},
    {"Local co-op", "本地双人"},
    {"Settings", "设置"},
    {"Commands", "命令"},

    // ---- The rows' names and values --------------------------------------
    {"Hosting", "房间已开"},
    {"Starting...", "启动中…"},
    {"Joined", "已加入"},
    {"Joining...", "加入中…"},
    {"Copy", "复制"},
    {"Paste", "粘贴"},
    {"Same network or VPN", "同一网络或 VPN"},
    {"Stop hosting", "停止房间"},
    {"Start hosting", "创建房间"},
    {"Stop", "停止"},
    {"Start", "开始"},
    {"Press again to confirm", "再按一次确认"},
    {"Players", "人数"},
    {"Copy your answer code", "复制你的邀请码"},
    {"Leave the game", "离开房间"},
    {"Leave", "离开"},
    {"Join", "加入"},
    {"Clear", "清空"},
    {"Open the chat", "打开聊天"},
    {"Your name", "你的名字"},
    {"Link's look", "林克外观"},
    {"By player number", "按玩家编号"},
    {"Players when you host", "开房人数"},
    {"Proximity voice chat", "附近语音"},
    {"Off", "关闭"},
    {"On", "开启"},

    // ---- Bottom prompts the module hands over ----------------------------
    // (Hookshot looks the ones it draws itself up too; these cover the module's
    // own page words, which reach the strip through HosCoopMenuPage.)
    {"Open", "打开"},
    {"Type", "输入"},
    {"Choose", "执行"},
    {"Change", "更改"},
    {"Back", "返回"},
    {"Close", "关闭"},
    {"Done", "完成"},
    {"Cancel", "取消"},

    // ---- The pages' help -------------------------------------------------
    {"Starts a game on this PC and makes a code. Send the code to your friends; they choose Join a "
     "game and paste it. They play on your save.",
     "在本机开房并生成邀请码。发给朋友，他们选「加入房间」粘贴即可，在你的存档上玩。"},
    {"Joins a friend's game with the code they sent you. You play on their save; your own saves "
     "are not touched.",
     "用朋友发来的邀请码加入。你在他存档上玩，自己的存档不动。"},
    {"You are in a friend's game. To host your own, leave it first: Join a game, then Leave the game.",
     "你在朋友的房间里。想自己开房，先离开：加入房间 → 离开房间。"},
    {"Your game: the code for your friends, who joined, and Stop hosting.",
     "你的房间：邀请码、已加入的人、停止房间。"},
    {"You are hosting. To join a friend's game, stop yours first: Host a game, then Stop hosting.",
     "你正在开房。想加入朋友的房间，先停止自己的：创建房间 → 停止房间。"},
    {"The game you joined, and Leave the game.", "你加入的房间，以及离开房间。"},
    {"Two players on this PC.", "同一台电脑两人游玩。"},
    {"Your name, Link's look, how many players can join your game, voice chat, the chat key, which controller this game reads, and players on the map.",
     "名字、林克外观、房间人数上限、语音聊天、聊天键、本游戏读取哪个手柄，以及地图上的玩家。"},
    {"The chat's commands, and the key that opens the chat.", "聊天命令，以及打开聊天的按键。"},
    {"Only when a friend's game shows an answer code (their way in was blocked): copy the code they "
     "send you, then press this.",
     "仅当朋友的游戏显示「邀请码」（他被路由器挡住）时：复制他发来的码，再按这里。"},
    {"For friends in the same house, on your home network: copies one line with this PC's address. They paste it in Join a game instead of the code.",
     "给同屋、同一家庭网络的朋友：复制含本机地址的一行，他在「加入房间」粘贴这一行而不是邀请码。"},
    {"Ends your game for everyone in it.", "结束房间，所有人都退出。"},
    {"Starts a game on this PC and makes a code for your friends.", "在本机开房并生成邀请码。"},
    {"The most players in your game, you included.", "房间人数上限（含你自己）。"},
    {"Your friend's router blocks the way in: send them this answer code (it is copied "
     "already); they paste it on their Host page.",
     "朋友的路由器挡住了入口：把这个邀请码发给他（已复制），他在「创建房间」页粘贴。"},
    {"Leaves your friend's game. Their game goes on without you.", "离开朋友的房间，他的房间继续。"},
    {"Joins the last game you were in, with the same code. It works while your friend is still "
     "hosting that game.",
     "用同一邀请码回到上次的房间（朋友仍在开房时有效）。"},
    {"Joins your friend's game.", "加入朋友的房间。"},
    {"Split screen (experimental): two full games on this PC.", "分屏（实验性）：在这台电脑上运行两个完整游戏。"},
    {"1. Two kits (or Nucleus Co-op), each started once.", "1. 两个套件（或 Nucleus Co-op），各启动一次。"},
    {"2. Each game its own controller: Settings > Controller.", "2. 每个游戏用自己的手柄：设置 > 手柄。"},
    {"3. Host in one game, Join in the other (Same network row).", "3. 一个游戏里创建房间，另一个里加入（同一网络那一行）。"},
    {"Steps: PLAY-LAN.md. Native split screen comes later.", "步骤：PLAY-LAN.md。原生分屏以后提供。"},
    {"The chat key is off. To chat, choose a key in Settings, Chat key.", "聊天键已关闭。要聊天，请在「设置 → 聊天键」里选一个键。"},

    // ---- The Commands page -----------------------------------------------
    {"Lists the other players, with their numbers.", "列出其他玩家及编号。"},
    {"Takes you to that player: the whole name, the start of it, or the player's number (/teleport 2). In another "
     "place, talk to someone or read a sign within a minute to travel. Not during a cutscene, a talk or a boss "
     "fight.",
     "传送到该玩家：全名、名字开头或编号（/teleport 2）。跨区域时，先在一分钟内和某人对话或读告示牌。过场、对话、Boss 战中不可用。"},
    {"The same as /teleport.", "同 /teleport。"},
    {"Says whether players can hurt each other (PvP) in this game.", "查看本房间是否允许玩家互相伤害（PvP）。"},
    {"The host only: lets players hurt each other, or stops it, for everyone.",
     "仅房主：为所有人开启或关闭玩家互相伤害。"},

    // ---- The Settings page ----------------------------------------------
    {"The name the other players see: 1 to 16 characters, typed with the keyboard.",
     "其他玩家看到的名字：1 到 16 个字符，用键盘输入。"},
    {"The colour of your Link's tunic and cap, as you and the other players see it. By player "
     "number: each player's own colour.",
     "你的林克衣服和帽子的颜色（你和别人看到的）。按玩家编号：每人一个颜色。"},
    {"The most players in a game you host, you included.", "你开房时的人数上限（含你自己）。"},
    {"Talk with players near your Link through your microphone; they sound quieter the farther away "
     "they are. Off: you neither send nor hear voices.",
     "用麦克风和靠近你的玩家说话；距离越远声音越小。关闭：不收也不发。"},

    // ---- Notes, the gold line, the banner --------------------------------
    {"Your name: 1 to 16 characters. It was not changed.", "名字需 1 到 16 个字符，未修改。"},
    {"Co-op is on", "联机已开启"},
    {"Starting your game...", "正在创建房间…"},
    {"Hosting: waiting for friends", "房间已开：等待朋友加入"},
    {"In a friend's game", "已在朋友房间"},
    {"Co-op started with the game (Host.bat, Join.bat or coop.ini). To host or join another game, quit and start the "
     "game again.",
     "本局联机是随游戏启动的（Host.bat、Join.bat 或 coop.ini）。要另开或加入其他房间，请退出游戏重开。"},
    {"Not now.", "现在不行。"},
    {"Co-op started with the game: Host.bat, Join.bat or coop.ini.", "联机随游戏启动：Host.bat、Join.bat 或 coop.ini。"},
    {"Who is in the game: the Lobby tab.", "房间里有谁：看大厅页。"},
    {"To host or join another game, start the game again.", "要另开或加入其他房间，请重开游戏。"},

    // ---- Notes from the tab's own actions -------------------------------
    {"Co-op is on already in this game: stop it first, or start the game again.",
     "本局联机已经在跑了：先停止，或者重开游戏。"},
    {"Co-op stopped. You play on alone.", "联机已停止，你独自游玩。"},
    {"The server is not running yet.", "服务器还没起来。"},
    {"Your clipboard is empty: copy your friend's answer code first, then press this again.",
     "剪贴板是空的：请先复制朋友发来的邀请码，再按一次这里。"},
    {"That answer code could not be used: host again and ask your friend to join again.", "这个邀请码用不了：请重新开房，并让朋友重新加入。"},
    {"The clipboard could not be used: write the code down instead.", "剪贴板用不了：请把码记下来。"},
    {"answer code taken: connecting to your friend", "已接受邀请码：正在连接朋友"},
    {"Connected!", "已连接！"},
    {"A settings file could not be written.", "有一个设置文件写不进去。"},
    {"No co-op kit found with this game: only your name was saved (coop.ini).",
     "这个游戏旁边没找到联机套件：只保存了你的名字（coop.ini）。"},
    {"Saved. Co-op is on: some settings count the next time you host or join.",
     "已保存。本局联机在跑：部分设置下次开房/加入时才生效。"},
    {"Link wears it when this menu closes.", "关闭此菜单后林克就会换上。"},

    // ---- Lines built around a code, a name or a number -------------------
    // Tr()'s shapes fill in the middle where the {} is: "Hosting: 3 players"
    // is looked up as "Hosting: {} players". A middle that is a word of the
    // table too ("invite code", "hosting") is translated with it.
    {"No {} yet.", "还没有{}。"},
    {"Copied: {}", "已复制：{}"},
    {"Join {} again", "再次加入 {}"},
    {"Hosting: {} players", "房间中：{} 人"},
    {"Co-op is on: {} players", "联机已开启：{} 人"},
    {"{} friend(s) joined.", "{} 位朋友已加入。"},
    {"Friends on your {} paste this line in Join (address and password):",
     "同属{}的朋友把这一行粘贴到「加入房间」（地址+密码）："},
    {"Friends on your {} paste this line in Join (no password needed):",
     "同属{}的朋友把这一行粘贴到「加入房间」（不需要密码）："},
    {"Getting {}'s save...", "正在获取 {} 的存档…"},
    {"Loading {}'s save...", "正在载入 {} 的存档…"},
    {"{}'s save is not here yet (it still loads by itself if it comes): Continue plays your own save, New Game starts a new one.",
     "{} 的存档还没到（到了仍会自动载入）：继续游戏用自己的存档，新游戏开一个新的。"},
    {"{} has no save yet: New Game starts one, Continue plays your own.",
     "{} 还没有存档：新游戏开一个，继续游戏用自己的。"},
    {"Press Continue to play {}'s save.", "按「继续游戏」玩 {} 的存档。"},
    {"Press {} in the game to open the chat box; Enter sends, Esc closes. A line that starts with / is a command, not chat. To use another key: Settings, Chat key.",
     "游戏中按 {} 打开聊天框；回车发送，Esc 关闭；以 / 开头的行是命令。改键：「设置 → 聊天键」。"},
    {"invite code", "邀请码"},
    {"answer code", "邀请码"},

    // ---- Host's and Join's plain status (PlainStatus) --------------------
    {"That answer code didn't work: ask your friend to copy it again.",
     "这个邀请码无效：请朋友再复制一次。"},
    {"Your code for friends is still:", "给朋友的邀请码仍是："},
    {"That code is not right.", "这个码不对。"},
    {"Ask your friend to copy their code again and send it to you.",
     "请朋友再复制一次他的码发给你。"},
    {"Another co-op window is already open on this PC.", "这台电脑上已经开着一个联机窗口。"},
    {"Close it (or restart the PC), then press Host again.",
     "关掉它（或重启电脑），再按一次「创建房间」。"},
    {"Close it (or restart the PC), then press Join again.",
     "关掉它（或重启电脑），再按一次「加入房间」。"},
    {"Co-op could not start.", "联机没能启动。"},
    {"Check that this PC is online, then try again. If it keeps failing, restart the game.",
     "先确认这台电脑联网，再试一次。一直失败就重启游戏。"},
    {"Your name is too long.", "你的名字太长。"},
    {"Pick a shorter one in Multiplayer, Settings.", "在「联机 → 设置」里换一个短一点的。"},
    {"It is copied: paste it into your chat with them (Ctrl+V).",
     "已复制：粘贴到和朋友的聊天里（Ctrl+V）。"},
    {"No code could be made: your internet connection blocks it.",
     "生成不了邀请码：你的网络挡住了。"},
    {"Friends on the same home network or VPN can still join.",
     "同屋或同一 VPN 的朋友仍然能加入。"},
    {"Your router may block friends: if they cannot join, turn on UPnP in the router's settings.",
     "路由器可能挡住朋友：如果他们进不来，在路由器设置里打开 UPnP。"},
    {"Hosting did not start.", "房间没有开起来。"},
    {"Check that this PC is online, then press Host again.",
     "先确认这台电脑联网，再按一次「创建房间」。"},
    {"Your friend's router blocks the way in.", "朋友的路由器挡住了入口。"},
    {"Send your friend this answer code; they press \"Paste answer code\" on their Host page:",
     "把这个邀请码发给朋友，让他在「创建房间」页按「粘贴朋友的邀请码」："},
    // Row 209: still no way in after the helper's wait
    {"If they pasted it and nothing happens, both routers are strict or a provider shares one address (CGNAT): both join a free VPN network (Radmin VPN or Tailscale); the host copies the line from \"VPN\" on their Host page and you paste it in Join a game.",
     "粘贴后没反应：路由器严格或 CGNAT。两人装 Radmin VPN 或 Tailscale，房主复制「VPN」行给你。"},
    {"Or ask them to turn on UPnP in their router's settings and host again.",
     "或者请他打开路由器的 UPnP 再开一次房。"},
    {"Connected! Choose your file and play.", "已连接！选择存档开始玩。"},
    {"Your friend could not be reached.", "联系不上你的朋友。"},
    {"Check that they are hosting right now and that the code is their newest one.",
     "确认他此刻正在开房，而且这个码是他最新的。"},
    {"Same home network or VPN as them? Ask for the line from \"Same network\" or \"VPN\" on their Host page.",
     "和他同屋或同一 VPN？让他给你「同一网络」或「VPN」那一行。"},

    // ---- Same network or VPN (LanLines) ----------------------------------
    {"No home-network or VPN address was found on this PC.",
     "这台电脑上没找到内网或 VPN 地址。"},
    {"On a VPN? Start your VPN program (Radmin VPN, Hamachi), then press this again.",
     "在用 VPN？先启动 VPN 程序（Radmin VPN、Hamachi），再按一次这里。"},
    {"Type it into your chat with them, exactly as it is.",
     "原样敲进和朋友的聊天里。"},
    {"If that does not work, try another of this PC's addresses in its place:", "如果不行，换用本机的另一个地址："},
    {"If Windows asks about the firewall, allow the game on private networks.",
     "如果 Windows 问防火墙，允许游戏在专用网络上通行。"},
    {"home network", "内网"},

    // ---- Join's checks, and the host's save at the title -----------------
    {"Paste or type the invite code your host sent you first.",
     "请先粘贴或输入房主发来的邀请码。"},
    {"That invite code is not right; ask the host to copy it again.",
     "这个邀请码不对：请房主再复制一次。"},
    {"The join password after the address: no spaces, at most 128 characters.",
     "地址后面的加入密码：不能有空格，最多 128 个字符。"},
    {"That is not an invite code or a server address.", "这不是邀请码，也不是服务器地址。"},

    // ---- The title screen's prompt ---------------------------------------
    {"Multiplayer: {}", "联机：{}"},
    {"hosting", "开房中"},
    {"joining", "加入中"},
    {"joined", "已加入"},

    // ---- The chat box and the player list --------------------------------
    {"Say something (Enter sends, Esc closes)", "说点什么（回车发送，Esc 关闭）"},
    {"Player", "玩家"},
    {"State", "状态"},
    {"Ping", "延迟"},
    {"Place", "地点"},
    {"Scene", "场景"},
    {" (you)", "（你）"},
    {"?", "?"},

    // ---- The cheats panel ------------------------------------------------
    {"Co-op item cheats (debug): a click or Enter gives, F8 or Esc closes",
     "联机物品作弊（调试）：点击或回车给予，F8 或 Esc 关闭"},
    {"Find: ", "查找："},
    {"Quick gifts (type to find any item flag):", "快捷礼物（输入可查找任意物品标记）："},
    {"Item flags with that in the name:", "名字里含该字串的物品标记："},
    {"(none)", "（无）"},
    {"Gold Skulltula token (+1)", "金骷髅徽章（+1）"},
    {"Heart piece (+1, count only, no heart shown)", "心之碎片（+1，只计数，不显示心）"},
    {"Heart container (+1 heart)", "心之容器（+1 颗心）"},
    {"Small key, Forest Temple (+1)", "小钥匙，森之神殿（+1）"},
    {"Hookshot", "钩索"},
    {"Song of Storms", "暴风之歌"},

    // ---- 0.11: the rows and lines added since (pr224 merge) -------------
    {"Same network", "同一网络"},
    {"Paste answer code (or Ctrl+V)", "粘贴朋友的邀请码（或 Ctrl+V）"},
    {"For friends on a VPN with you (Radmin VPN, Hamachi, ZeroTier, Tailscale, WireGuard): copies one line with this PC's VPN address. They paste it in Join a game instead of the code.",
     "给同一 VPN 的朋友：复制含你 VPN 地址的一行，他在「加入房间」粘贴它（不是邀请码）。"},
    {"Customize Link", "自定义林克"},
    {"A colour for each part of your tunics, shields, swords, boots and gauntlets, with a picture. Your Link wears it when you close the menu.",
     "为束衣、盾、剑、靴子和护手的每个部位选颜色，附效果图。关闭菜单时林克换上。"},
    {"Chat key", "聊天键"},
    {"The key that opens the chat box in the game. Off: no chat box.", "游戏中打开聊天框的键。关闭：没有聊天框。"},
    {"Controller", "手柄"},
    {"Which controller this game reads: all of them (only while its window is in front), one of them (also behind another window: two games on one PC, each with its own), or none.",
     "本游戏读取哪个手柄：全部（窗口在前台时）、其中一个（后台也读），或不读。"},
    {"Keyboard and mouse", "键盘和鼠标"},
    {"Window in front: the keyboard and mouse count while this game's window is in front. Also in background: the keys count behind other windows too. Off: neither (a controller only).",
     "窗口在前台：仅本游戏在前台时键鼠有效。后台也有效：其他窗口后面按键也算。关闭：都不用。"},
    {"Show players on map", "在地图上显示玩家"},
    {"The other players as arrows in their colours on the minimap and on the Map page's area and dungeon maps (not the world map). Off: neither shows them.",
     "其他玩家以自己颜色的箭头显示在小地图和地图页上（世界地图不显示）。关闭：不显示。"},
    {"Names on map", "地图上的名字"},
    {"Each player's name beside their arrow on the maps. Off: the arrows only.", "地图上每个箭头旁显示玩家名字。关闭：只显示箭头。"},
    {"Split screen (experimental) runs two full games on this PC, one per player: about 10 GB of RAM each and a strong graphics card. Start two kits (or use Nucleus Co-op), give each game its own controller in Settings, Controller (controller 1, controller 2 or the keyboard), then Host a game in one and Join a game in the other with the Same network line. The steps are in PLAY-LAN.md. Native split screen, one game for both, comes in a later release.",
     "分屏（实验性）：本机一人一个游戏（各约 10 GB 内存）；两个套件一建一加，见 PLAY-LAN.md。"},
    {"No home-network address was found on this PC.", "这台电脑上没找到家庭网络地址。"},
    {"Friends somewhere else join with your invite code; on a VPN with you, they use the VPN row.",
     "不在同屋的朋友用邀请码加入；和你同一 VPN 的朋友用「VPN」那一行。"},
    {"No VPN found.", "没找到 VPN。"},
    {"Using one (Radmin VPN, Hamachi, ZeroTier, Tailscale, WireGuard)? Start it, then press this again.",
     "在用 VPN（Radmin VPN、Hamachi、ZeroTier、Tailscale、WireGuard）？先启动它，再按一次这里。"},
    {"Host a game first: a friend's answer code is pasted while you host.", "请先开房：朋友的邀请码要在开房时粘贴。"},
    {"There is no invite code this time, so no answer code: friends on the same network or a VPN use the Same network or the VPN row.",
     "这次没有邀请码：同屋或同 VPN 的朋友请用「同一网络」或「VPN」那一行。"},
    {"No co-op kit found with this game: the choice counts until the game closes.", "这个游戏旁边没找到联机套件：这个选择到游戏关闭前有效。"},
    {"A settings file could not be written: the choice counts until the game closes.", "有一个设置文件写不进去：这个选择到游戏关闭前有效。"},
    {"The clipboard could not be read (another program had it open): press this again.", "剪贴板读不了（被别的程序占用）：再按一次这里。"},
    {"That is your own invite code: copy the answer code your friend sends back to you.", "这是你自己的邀请码：要复制的是朋友回传给你的那个。"},
    {"Getting {}'s save: it loads by itself when it is here...", "正在获取 {} 的存档：到了会自动载入…"},
    {"{}'s game ended before the save came: Continue plays your own save, New Game starts a new one.",
     "{} 的游戏在存档送到前结束了：继续游戏用自己的存档，新游戏开一个新的。"},
    {"Host save loading, don't load a save.", "房主存档载入中，先别载入存档。"},
    {"Success, load any save.", "成功，载入任意存档。"},
    {"Success, load any save for changes to occur.", "成功，载入任意存档以生效。"},
    {"You joined with a file loaded: the host's save is coming. To play from the host's progress, go back to the "
     "title and load a save once the chat says Success.",
     "你在已载入存档时加入：房主的存档正在传来。要从房主的进度游玩，请回到标题画面，等聊天栏显示“成功”后再载入存档。"},
    {"That save loaded before the host's save was in: go back to the title and load a save after Success.",
     "这个存档在房主存档送到前就载入了：回到标题画面，等「成功」后再载入存档。"},
    {"The host's save did not come: play on, or join again to get it.", "房主的存档没有送到：继续玩，或重新加入来获取。"},
    {"The host has no save yet: New Game starts one, Continue plays your own.", "房主还没有存档：新游戏开一个，继续游戏用自己的。"},
    {"Getting {}'s save: don't load a save yet...", "正在获取 {} 的存档：先别载入存档…"},
    {"{}'s save is in: load any save.", "{} 的存档已到：载入任意存档。"},
    {"{}'s save is not here yet (the chat says Success when it is): Continue plays your own save, New Game starts a new one.",
     "{} 的存档还没到（到了聊天会显示「成功」）：继续游戏用自己的存档，新游戏开一个新的。"},

    // ---- The Lobby and Mods tabs (0.11) --------------------------------
    {"Lobby", "大厅"},
    {"Mods", "模组"},
    {"You are not in a game.", "你不在任何游戏里。"},
    {"Host one or join a friend's on the Multiplayer tab; the players show here.", "在「联机」页创建房间或加入朋友的房间，玩家会显示在这里。"},
    {"The players show here once this game is in the session.", "这局进了游戏后，玩家会显示在这里。"},
    {"Load your file to play: the others see you once you do.", "载入存档才能玩：载入之后其他玩家才看得到你。"},
    {"Puts the invite code on the clipboard. Share it in DMs only (it contains your internet address); your friend pastes it in Join a game.",
     "把邀请码复制到剪贴板。只私聊发给朋友（里面有你的公网地址）；他把它粘贴到「加入房间」里。"},
    {"Co-op is starting...", "联机正在启动…"},
    // Row 208: the Lobby tab while this game is not in the session yet
    {"The host has to let you in.", "房主需要让你进入。"},
    {"They answer with /allow in their chat. This page joins by itself once they do.", "房主在聊天里输入 /allow 回应。回应后这里会自动加入。"},
    {"The host's game has not answered yet.", "房主的游戏还没有回应。"},
    {"Ask the host to choose Host (Multiplayer tab, or the title screen). Keep this page open: it joins by itself.", "请房主选择「创建房间」（「联机」页或标题画面）。保持此页打开：会自动加入。"},
    {"Ask the host to choose Host (Multiplayer tab, or the title screen). If they host already, send them this answer code: {}", "请房主选“创建房间”（联机页或标题）。已建的话，把这个回应码发给他：{}"},
    {"Joining the host's game...", "正在加入房主的游戏…"},
    {"Looking for the host's game...", "正在寻找房主的游戏…"},
    {"Open place", "空位"},
    {"Invite", "邀请"},
    {"Copy the invite code", "复制邀请码"},
    
    {"The invite code is not ready yet (see the Multiplayer tab).", "邀请码还没准备好（见「联机」页）。"},
    {"Only the host has the invite code: ask them for it.", "只有房主有邀请码：向他要。"},
    {"Host's game", "房主的游戏"},
    {"Not known yet", "还不知道"},
    {"Host", "房主"},
    {"Mute their voice (only you)", "屏蔽他的语音（只对你）"},
    {"You stop hearing them. Only in your game: nobody is told.", "你不再听到他说话。只在你这边生效，不会通知任何人。"},
    {"Mute their chat (only you)", "屏蔽他的聊天（只对你）"},
    {"Their chat lines stop showing in your game. Nobody is told.", "他的聊天不再显示在你的游戏里。不会通知任何人。"},
    {"Teleport to them", "传送到他身边"},
    {"Your Link goes to where they stand, as /teleport does (they must not be busy or in a boss fight).",
     "你的林克传送到他站的位置，效果同 /teleport（他不能正在忙碌或打 BOSS）。"},
    {"This is you. Pick another player to mute them or go to them.", "这是你自己。选择其他玩家可以屏蔽他或传送到他那里。"},
    {"Mute their voice for everyone", "对所有人屏蔽他的语音"},
    {"The server stops passing their voice on to anyone.", "服务器不再把他的语音转发给任何人。"},
    {"Mute their chat for everyone", "对所有人屏蔽他的聊天"},
    {"The server drops their chat lines.", "服务器会丢弃他的聊天消息。"},
    {"Kick", "踢出"},
    {"Takes them out of the game. They can join again.", "把他踢出游戏，他还能再加入。"},
    {"Ban for this session", "本局封禁"},
    {"Takes them out; they cannot join again, under any name, until you stop hosting.", "把他踢出；在你停止开房之前，他换任何名字都进不来。"},
    {"Press again to kick", "再按一次踢出"},
    {"Press again to ban", "再按一次封禁"},
    {"The invite code is on the clipboard.", "邀请码已放进剪贴板。"},
    {"Resync from host", "从房主重新同步"},
    {"Gets the host's save again. Back on the title, it is switched to once the chat says Success; while you play nothing changes until then. Your own saves are never touched.", "重新取房主的存档：回标题，聊天显示 Success 后载入即可；你的档不变。"},
    {"Asked the host for its save: the chat says how it goes.", "已向房主要存档：进展见聊天。"},
    {"The players of your game show here once you host or join.", "开房或加入后，你游戏里的玩家会显示在这里。"},
    {"downed", "倒地"},
    {"out", "出局"},
    {"fainted", "力尽"},
    {"talking", "说话中"},
    {"muted", "已静音"},
    {"voice", "语音"},
    {"chat", "聊天"},
    {"voice and chat", "语音和聊天"},
    {"Off / On", "关 / 开"},
    {"red", "红色"},
    {"orange", "橙色"},
    {"yellow", "黄色"},
    {"green", "绿色"},
    {"cyan", "青色"},
    {"blue", "蓝色"},
    {"purple", "紫色"},
    {"pink", "粉色"},
    {"white", "白色"},
    {"black", "黑色"},
    {"brown", "棕色"},
    {"gray", "灰色"},
    {"grey", "灰色"},
    {"This mod is gone from the folder.", "这个模组已从文件夹里消失。"},
    {"Randomizer", "随机模式"},
    {"Off: the game leaves this mod out from its next start.", "关闭：游戏下次启动时不会加载这个模组。"},
    {"(empty)", "（空）"},
    {"In this co-op game the host sets this.", "联机时由房主设置。"},
    {"Counts after a restart.", "重启后生效。"},
    {"Type or Ctrl+V, then Enter. Esc: as it was.", "输入或按 Ctrl+V，然后按 Enter。Esc：保持原样。"},
    {"{} characters ({} of {} bytes)", "{} 个字符（{} / {} 字节）"},
    {"Reset the game to use the changes.", "重启游戏以应用改动。"},
    {"Switch", "切换"},
    {"Co-op: waiting for the host's list of mods.", "联机：正在等待房主的模组列表。"},
    {"Co-op: your mods match the host's.", "联机：你的模组与房主一致。"},
    {"Host: {}", "房主：{}"},
    {"Host: {} (you)", "房主：{}（你）"},
    {"{} (you)", "{}（你）"},
    {"Players  {}", "玩家  {}"},
    {"Player {}", "玩家 {}"},
    {", the host", "，房主"},
    {"{} hearts", "{} 颗心"},
    {"{} ms", "{} 毫秒"},
    {"{} / {} hearts", "{} / {} 颗心"},
    {"{} more player can join", "还能进 {} 人"},
    {"{} more players can join", "还能进 {} 人"},
    {"The host muted their {} for everyone.", "房主对所有人屏蔽了他的{}。"},
    {"Teleporting to {}: the chat says how it goes.", "正在传送到 {}：过程会显示在聊天里。"},
    {"Kicking {}.", "正在踢出 {}。"},
    {"Banning {}.", "正在封禁 {}。"},
    {"Restart needed: {}", "需要重启：{}"},
    {"No mods in {}. Put each mod in its own folder there.", "{} 里没有模组。每个模组放一个自己的文件夹。"},
    {"Randomizer: {}", "随机模式：{}"},
    {"Co-op: {}", "联机：{}"},
    {"Player {} (you)", "玩家 {}（你）"},
    {"Player {}. Press to see what you can do.", "玩家 {}。按这里查看能做些什么。"},
    {"Player {}. Press to see yourself.", "玩家 {}。按这里查看自己的情况。"},
    {"Voice mode", "语音模式"},
    {"Open mic: you are heard whenever you speak (silence and quiet noise are not sent). Push to talk: only while you hold {}. On speakers, not headphones? Push to talk keeps the others' voices from coming back to them through your microphone.",
     "自由麦：说话即被听到（静音和轻声不发送）。按键说话：按住 {} 才发送；用音箱时建议开。"},
    {"Starts a game on this PC and makes a code. Send the code to your friends; they choose Join a game and paste it. They play on your save.",
     "在本机开房并生成邀请码。把码发给朋友，他们选「加入房间」粘贴。他们玩的是你的存档。"},
    {"Joins a friend's game with the code they sent you. You play on their save; your own saves are not touched.",
     "用朋友发来的邀请码加入他的房间。你玩他的存档，自己的存档不受影响。"},
    {"Only when a friend's game shows an answer code (their way in was blocked): copy the code they send you, then press this.",
     "仅当朋友的游戏显示「邀请码」（他被路由器挡住）时：复制他发来的码，再按这里。"},
    {"Your friend's router blocks the way in: send them this answer code (it is copied already); they paste it on their Host page.",
     "朋友的游戏被路由器挡住了：把这个邀请码发给他（已复制），他粘贴到自己的「创建房间」页。"},
    {"Joins the last game you were in, with the same code. It works while your friend is still hosting that game.",
     "用同一邀请码回到上次的房间（朋友仍在开房时有效）。"},
    {"The colour of your Link's tunic and cap, as you and the other players see it. By player number: each player's own colour.",
     "你的林克束衣和帽子的颜色，你自己和其他玩家看到的样子。按玩家编号：每人用自己的颜色。"},
    {"Talk with players near your Link through your microphone; they sound quieter the farther away they are. Off: you neither send nor hear voices.",
     "用麦克风与林克附近的玩家说话；离得越远声音越小。关闭：不发送也不接收语音。"},
    {"Push to talk", "按键说话"},
    // (the start screen's ask for a /bugreport after a crash, coop_problem_ask.h kWords: 40 bytes each at most)
    {"The game crashed last time.", "游戏上次崩溃了。"},
    {"Loading got stuck last time.", "上次载入卡住了。"},
    {"Please send /bugreport on Discord", "请在 Discord 发送 /bugreport"},
    {"with the zip of collect-logs.cmd.", "附上 collect-logs.cmd 的压缩包。"},
    {"OK", "确定"},
    // (a character not downloaded, Snail's Character Select: coop_char_slots.h MissingLine)
    {"This character is not downloaded: press N at the kit's start to get Snail's NPC characters.", "这个角色还没下载：在套件启动时按 N，即可获取 Snail 的 NPC 角色。"},
    {"A player", "一名玩家"},
    {"{} plays a character you have not downloaded, shown as Link (press N at the kit's start to get Snail's NPC characters).", "{} 用的角色你还没下载，显示为林克（在套件启动时按 N，即可获取 Snail 的 NPC 角色）。"},
    {"Player {} plays a character you have not downloaded, shown as Link (press N at the kit's start to get Snail's NPC characters).", "玩家 {} 用的角色你还没下载，显示为林克（在套件启动时按 N，即可获取 Snail 的 NPC 角色）。"},
    {"Open mic", "自由麦"},
    {"The host only: takes that player out of the game. They can join again.", "仅房主：把该玩家踢出游戏。他还能再加入。"},
    {"The host only: takes that player out, and they cannot join again, under any name, until the host stops hosting.",
     "仅房主：把他踢出；在房主停止开房之前，他换任何名字都进不来。"},
    {"The host: nobody hears that player's voice or sees their chat (the server stops passing them on); add voice or chat for only that (/mute 2 voice). Anyone else: you stop hearing and seeing them yourself, and nobody is told.",
     "房主：所有人不再听到看到他（加 voice 或 chat 只限其一）；其他人：只有你自己。"},
    {"Undoes /mute (add voice or chat for only that).", "撤销 /mute（只对语音或聊天就加 voice 或 chat）。"},
    {"Takes you to that player: the whole name, the start of it, or the player's number (/teleport 2). In another place, talk to someone or read a sign within a minute to travel. Not during a cutscene, a talk or a boss fight.",
     "传送到该玩家：全名、开头或编号（/teleport 2）。过场动画、对话或 BOSS 战中不行。"},
    
    
    {"VPN", "VPN"},
    {"Your friend's router blocks the way in: send them this answer code (it is copied already); they paste it on their Host page.",
     "朋友的游戏被路由器挡住了：把这个邀请码发给他（已复制），他粘贴到自己的「创建房间」页。"},
    
    {"You", "你"},
    {"You are down", "你倒下了"},
    {"is reviving you", "正在救你"},
    {"Reviving", "正在救"},
    {"Hold B to revive", "按住 B 施救"},
    {"Watching", "正在观看"},
    {"A: next player", "A：下一位玩家"},
    {"(out of sight)", "（不在视野内）"},
    {"all", "全部"},
    {"none (keyboard + mouse)", "不读（键盘和鼠标）"},
    {" (not connected)", "（未连接）"},
    {"window in front", "窗口在前台"},
    {"also in background", "后台也有效"},
    {"off", "关闭"},
    {"Tunic", "束衣"},
    {"Kokiri Tunic", "科奇里束衣"},
    {"Goron Tunic", "哥隆束衣"},
    {"Zora Tunic", "佐拉束衣"},
    {"Hylian Shield", "海利亚盾"},
    {"Mirror Shield", "镜盾"},
    {"Deku Shield", "德库盾"},
    {"Kokiri Sword", "科奇里剑"},
    {"Master Sword", "大师之剑"},
    {"Biggoron's Sword", "大古隆之剑"},
    {"Boots", "靴子"},
    {"Gauntlets", "护手"},
    {"Frame", "外框"},
    {"Face", "面"},
    {"Emblem", "纹章"},
    {"Rim", "边"},
    {"Mirror", "镜面"},
    {"Wood", "木"},
    {"Blade", "剑身"},
    {"Hilt", "剑柄"},
    {"Leather", "皮革"},
    {"Metal", "金属"},
    {"The tunic and the cap (one piece on adult Link).", "束衣和帽子（成年林克是连体的）。"},
    {"The red cloth; the gold trim and the plates stay.", "红色布料；金色滚边和甲片不变。"},
    {"The blue cloth and the scale pattern.", "蓝色布料和鳞片花纹。"},
    {"The metal rim, and the cross on the back.", "金属外框，以及背面的十字。"},
    {"The blue face.", "蓝色的盾面。"},
    {"The red bird; the gold Triforce stays.", "红色鸟纹；金色三角不变。"},
    {"The red rim.", "红色边。"},
    {"The mirror.", "镜面。"},
    {"The whole shield: it is one piece of wood.", "整个盾：它是一整块木头。"},
    {"The blade only: the grip is the Hilt below.", "仅剑身：握柄是下面的剑柄。"},
    {"The blade only: the grip and wings are the Hilt below; the gold stays.", "仅剑身：握柄和翼是下面的剑柄；金色部分不变。"},
    {"The leather grip.", "皮革握柄。"},
    {"The blue grip and wings; the gold and the gem stay.", "蓝色握柄和翼；金色部分与宝石不变。"},
    {"The blue grip.", "蓝色握柄。"},
    {"The leather of every pair: the Kokiri, Hover and Iron Boots (young Link's belts too).",
     "每一双的皮革：科奇里靴、浮空靴和铁靴（幼年林克的腰带也是）。"},
    {"The metal of the Silver and the Golden Gauntlets.", "银色护手和金色护手的金属部分。"},
    {"Cap trim", "帽子饰边"},
    {"The cap's own trims: young Link's headband and knot, adult Link's hood trims (the cap's cloth is the tunic's). The other players see it on you too.",
     "帽子自己的饰边：幼年林克的头带和结，成年林克的兜帽饰边；其他玩家也看得到。"},
    {"Same as tunic", "同束衣"},
    {"All parts to the game's own", "全部恢复游戏自带"},
    {"A Character Select character is picked: it keeps its own colours (X on its Characters page); these colours show on Link when you pick Link again.", "已选 Character Select 角色：它保留自己的配色（在其页面按 X）。"},
    {"Every part in the game's own colours again (the tunic: your player number's colour for the others).",
     "所有部位都恢复游戏自带的颜色（束衣：在其他玩家眼里是你编号对应的颜色）。"},
    {"Default colour", "游戏自带的颜色"},
    {"This part back to the game's own colour.", "把这个部位恢复成游戏自带的颜色。"},
    {"Back to the list of parts.", "回到部位列表。"},
    {"Preset", "预设"},
    {"Left and Right: the preset colours.", "左右：预设颜色。"},
    {"Mixed", "自定义"},
    {"Colour", "颜色"},
    {"Mix", "调色"},
    {"Red", "红"},
    {"Green", "绿"},
    {"Blue", "蓝"},
    
    {"OoT Remake Randomizer", "OoT Remake 随机模式"},
    {"Seed", "种子"},
    {"Game folder", "游戏文件夹"},
    {"OOTRR program", "OOTRR 程序"},
    {"On: the game plays a randomized seed (start a new save for it).", "开启：游戏按随机种子运行（需要开一个新存档）。"},
    {"Letters and digits. Empty: a new one is made. In co-op the host's seed is everyone's.",
     "字母和数字。留空：自动生成。联机时所有人用房主的种子。"},
    
    {"Only for other game files (1.1.1, with Pack, Banc, Event and System). Empty: the kit's own (romfs beside the game).",
     "只在用别的游戏文件时填（1.1.1，含 Pack、Banc、Event、System）。留空用套件自带的。"},
    {"Only for another OOTRR. Empty: the one the kit brings (tools\\ootrr beside the game).",
     "只在用别的 OOTRR 时填。留空：用工具包自带的（游戏旁边的 tools\\ootrr）。"},
    {"Shuffles chests, dungeon items and rewards (OOTRR). In co-op everyone plays the host's seed and every pickup is shared. A new seed needs a restart of the game, never a game build.",
     "打乱宝箱、迷宫道具和奖励（OOTRR）。联机共用房主的种子，拾取共享；换种子重启即可。"},
    
    {"Enemy forms", "敌人形态"},
    {"the co-op mod", "联机模组"},
    {"Always on: use its own On setting.", "常开：请用它自己的开关。"},
    {"Play as the enemies you beat: hold the left stick in (keyboard: Ctrl) to pick one. Off by default. In co-op the host's switch is everyone's.",
     "扮演你打败过的敌人：按住左摇杆（键盘：Ctrl）选一个。默认关闭。联机时以房主的开关为准。"},
    {"On: hold the left stick in to turn into an enemy you have beaten. In co-op the host's switch is everyone's.",
     "开启：按住左摇杆变成你打败过的敌人。联机时以房主的开关为准。"},
    {"By {}", "作者：{}"},
    {", version {}", "，版本 {}"},
    {"The order of the mods changed: it counts from the next start.", "模组顺序已改变：下次启动生效。"},
    {"changes at the next start.", "将在下次启动生效。"},
    
    {"below", "下层"},
    {"above", "上层"},
    {"By", "作者"},
    {", version", "，版本"},
    {"Push to talk: only while you hold", "按键说话：只有按住"},
    {"On speakers, not headphones? Push to talk keeps the others' voices from coming back to them through your microphone.", "用音箱而不是耳机？用按键说话可以避免别人的声音从你的麦克风传回去。"},
    {". Press to see ", "。按这里查看"},
    {"yourself.", "自己的情况。"},
    {"what you can do.", "能做些什么。"},
    {"Open mic: you are heard whenever you speak (silence and quiet noise are not sent).", "自由麦：你说话时大家都能听到（静音和轻声不会发送）。"},
    {", ", "，"},
    {"Host: ", "房主："},
    {"Default", "默认"},
    {"Easy", "简单"},
    {"Open world", "开放世界"},
    {"Keysanity", "钥匙乱序"},
    {"Full shuffle", "完全乱序"},

    {"IP address", "IP 地址"},
    {"Port", "端口"},
    {"Port when you host", "建房端口"},
    {"The UDP port other players reach you on (default 27510). Type a number from 1 to 65535; changing it while hosting restarts hosting: friends join again with the new code.",
     "其他玩家连你的 UDP 端口（默认 27510），1 到 65535。建房中改动会重建房间。"},
    {"The host's UDP port (default 27510). Type a number from 1 to 65535.",
     "房主的 UDP 端口（默认 27510）。输入 1 到 65535 之间的数字。"},
    {"The UDP port your game listens on when you host (default 27510). Type a number from 1 to 65535.",
     "你建房时游戏监听的 UDP 端口（默认 27510）。输入 1 到 65535 之间的数字。"},
    {"IP address: enter a valid IP address or host name (with optional :port). It was not changed.",
     "IP 地址：请输入有效的 IP 地址或主机名（可带 :端口），未修改。"},
    {"Port: enter a number from 1 to 65535. It was not changed.",
     "端口：请输入 1 到 65535 之间的数字，未修改。"},
    {"Password", "密码"},
    {"Password: no spaces, at most 128 characters. It was not changed.",
     "密码：不能有空格，最多 128 个字符，未修改。"},
    // The boss room's chat notices (lichii/hook/coop_boss.cpp, #50): "<name> took the blue warp".
    {"{} took the blue warp", "{} 进入了蓝色传送光"},
    {"{} left the boss room", "{} 离开了 Boss 房间"},
    // ---- Ours, on top of the co-op release before this one (the tabs, the chat's notices, the
    //      pickup notices, the item and place names) ----
    {"The blade.", "剑身。"},
    {"connection lost, reconnecting", "连接断了，正在重连"},
    {"connection too slow for the game's traffic, reconnecting", "连接太慢，跟不上游戏的数据，正在重连"},
    {"the host muted your chat: nobody sees it", "房主屏蔽了你的聊天：现在没人看得到"},
    {"you host now: the Lobby's host controls are yours", "你现在是房主：「大厅」页的房主操作归你了"},
    {"Difficulty: could not be sent", "难度：没能发出去"},
    {"teleport: wait until your game is loaded", "传送：等你的游戏载入好"},
    {"teleport: not during a cutscene or a talk", "传送：过场或对话时不行"},
    {"teleport: not during your boss fight", "传送：打 Boss 的时候不行"},
    {"teleport: stopped: your game got busy (a load, a cutscene or a fight)", "传送：已停下：你的游戏忙起来了（载入、过场或战斗）"},
    {"teleport: talk to someone or read a sign within a minute to go there", "传送：一分钟内和某人说话或读一个告示，就能过去"},
    {"teleport: the game did not change scene in time; stopped", "传送：游戏没能及时换场景，已停下"},
    {"teleport: stopped: the new scene did not settle", "传送：已停下：新场景没稳定下来"},
    {"teleport: off in this game (LICHII_COOP_TELEPORT=0)", "传送：本局关掉了（LICHII_COOP_TELEPORT=0）"},
    {"teleport: could not ask (not connected?)", "传送：问不到对方（没连上？）"},
    {"teleport: stopped: the connection was lost", "传送：已停下：连接断了"},
    {"lobby: not connected", "大厅：没连上"},
    {"lobby: could not be sent", "大厅：没能发出去"},
    {"Mods: yours now match the host's", "模组：你的和房主一致了"},
    {"child", "少年"},
    {"adult", "成年"},
    {"Normal", "普通"},
    {"Hard", "困难"},
    {"Custom", "自定义"},
    {" (not scaled)", "（不随人数）"},
    {"joined as player {}", "已加入：玩家 {}"},
    {"reconnected as player {}", "已重新连上：玩家 {}"},
    {"{} joined", "{} 加入了"},
    {"{} left", "{} 离开了"},
    {"server {}", "服务器：{}"},
    {"and {} more", "还有 {} 个"},
    {"teleport: next to {}", "传送：已经到 {} 身边"},
    {"teleport: asking {} where they are", "传送：在问 {} 在哪里"},
    {"teleport: {} is coming to you", "传送：{} 正在过来"},
    {"teleport: stopped: you left {}", "传送：已停下：你离开了 {}"},
    {"teleport: stopped: {} left", "传送：已停下：{} 离开了"},
    {"Difficulty: {} ({} players): life {}%, damage {}%, enemies {}%; bosses: life {}%, damage {}%", "难度 {}（{}人）生命{}% 伤害{}% 敌人{}% · Boss生命{}% 伤害{}%"},
    {"Difficulty: {} ({} player): life {}%, damage {}%, enemies {}%; bosses: life {}%, damage {}%", "难度 {}（{}人）生命{}% 伤害{}% 敌人{}% · Boss生命{}% 伤害{}%"},
    {"Difficulty: {}: life {}%, damage {}%, enemies {}%", "难度 {}：生命{}% 伤害{}% 敌人{}%"},
    {"teleport: going to {} in {}", "传送：去 {} 所在的 {}"},
    {"teleport: {} has gone on to {}; you are where they were. Type /teleport again to follow", "传送：{} 已经去了 {}；你到了他刚才的位置。再输一次 /teleport 就能跟过去"},
    {"teleport: {} is in {}, a place for {} Link; yours is {}", "传送：{} 在 {}，那是{}林克去的地方；你这边是{}"},
    {"teleport: {} is {} Link and you are {}: no teleport to another age's Link", "传送：{} 是{}林克，你是{}：不能传送到另一个时代的林克那里"},
    {"teleport: {} is busy now; you are where they were", "传送：{} 现在正忙；你到了他刚才的位置"},
    {"teleport: no answer from {}; you are where they were", "传送：{} 没回应；你到了他刚才的位置"},
    {"teleport: no answer from {} (an older build, or their game is busy)", "传送：{} 没回应（他的版本较旧，或者游戏正忙）"},
    {"teleport: {} is in a dungeon: you may need its items to get on from there", "传送：{} 在迷宫里：要从那里继续，可能需要里面的道具"},
    {"teleport: {} is in {}, a place /teleport cannot load (no start point known there)", "传送：{} 在 {}，那个地方 /teleport 载入不了（不知道起点）"},
    {"{}: not connected", "{}：没连上"},
    {"{}: only the host can do that", "{}：只有房主能做"},
    {"{}: could not be sent", "{}：没能发出去"},
    {"refused: {}", "被拒绝：{}"},
    {"Mods: yours differ from the host's ({}): see the Mods tab", "模组：你的和房主不一样（{}）：看「模组」页"},
    {"Mods: player {} ({}) has {} mods unlike yours", "模组：玩家 {}（{}）有 {} 个模组和你不一样"},
    {"Mods: player {} has {} mods unlike yours", "模组：玩家 {} 有 {} 个模组和你不一样"},
    {"Mods: player {} has {} mod unlike yours", "模组：玩家 {} 有 {} 个模组和你不一样"},
    {"Mods: player {} ({}) has {} mod unlike yours", "模组：玩家 {}（{}）有 {} 个模组和你不一样"},
    {"{} got the {} - you got one too!", "{} 拿到了{} —— 你也得到了一个！"},
    {"{} got the {} - you got them too!", "{} 拿到了{} —— 你也得到了！"},
    {"{} got the {}", "{} 拿到了{}"},
    {"{} found a Small Key ({}) - the group has {}", "{} 找到一把小钥匙（{}）—— 队伍现在有 {} 把"},
    {"{} got the map ({})", "{} 拿到了地图（{}）"},
    {"{} got the compass ({})", "{} 拿到了指南针（{}）"},
    {"{} got the Boss Key ({})", "{} 拿到了 Boss 钥匙（{}）"},
    {"{} got a Heart Container - your max health went up", "{} 得到一颗心之容器 —— 最大生命值提升了"},
    {"{} got a Heart Container", "{} 得到一颗心之容器"},
    {"{} got a Gold Skulltula token ({})", "{} 得到一枚金色骷髅蜘蛛徽章（{}）"},
    {"{} learned {}", "{} 学会了{}"},
    {"Synced with the group: {}", "已与队伍同步：{}"},
    {"{} loaded a save - the group follows it ({} changed)", "{} 载入了存档 —— 队伍跟着切换（{} 项变化）"},
    {"...and {} more from the group", "……还有 {} 条队伍的消息"},
    {"items", "道具"},
    {"songs", "歌曲"},
    {"keys", "钥匙"},
    {"maps and compasses", "地图和指南针"},
    {"heart containers", "心之容器"},
    {"tokens", "徽章"},
    {"other things", "其他东西"},
    {"Someone", "某人"},
    {"Pocket Cucco", "口袋咕咕鸡"},
    {"Pocket Egg", "口袋蛋"},
    {"Bomb Bag Small", "小炸弹袋"},
    {"Bomb Bag Medium", "中炸弹袋"},
    {"Bomb Bag Large", "大炸弹袋"},
    {"Bombchus", "炸弹鼠"},
    {"Piece of Heart", "心之碎片"},
    {"Heart Container", "心之容器"},
    {"Small Key", "小钥匙"},
    {"Boss Key", "Boss 钥匙"},
    {"Longshot", "长钩索"},
    {"Boomerang", "回旋镖"},
    {"Lens of Truth", "真实之镜"},
    {"Magic Bean", "魔法豆"},
    {"Magic Bean Pack", "魔法豆袋"},
    {"Mask Keaton", "基顿面具"},
    {"Mask Skull", "骷髅面具"},
    {"Mask Spooky", "恐怖面具"},
    {"Mask Gerudo", "格鲁德面具"},
    {"Mask Truth", "真实面具"},
    {"Mask Zora", "佐拉面具"},
    {"Mask Goron", "哥隆面具"},
    {"Mask Bunny", "兔子头巾"},
    {"Weird Egg", "奇怪的蛋"},
    {"Chicken", "咕咕鸡"},
    {"Zelda Letter", "塞尔达的信"},
    {"Weird Bottle", "奇怪的瓶子"},
    {"Empty Bottle", "空瓶"},
    {"Red Potion", "红药水"},
    {"Green Potion", "绿药水"},
    {"Blue Potion", "蓝药水"},
    {"Fairy", "妖精"},
    {"Fish", "鱼"},
    {"Milk", "牛奶"},
    {"Rutos Letter", "露多公主的信"},
    {"Poacher's Saw", "盗猎者的锯"},
    {"Broken Goron's Sword", "折断的大哥隆之剑"},
    {"Prescription", "处方"},
    {"Eyeball Frog", "眼球蛙"},
    {"Eyedrops", "眼药水"},
    {"Claim Check", "取货单"},
    {"Ocarina", "陶笛"},
    {"Stick", "木棒"},
    {"Nut", "坚果"},
    {"Bean", "豆子"},
    {"Hammer", "锤子"},
    {"Slingshot", "弹弓"},
    {"Bow", "弓"},
    {"Arrow", "箭"},
    {"Scale", "鳞"},
    {"Gauntlet", "护手"},
    {"Shield", "盾"},
    {"Sword", "剑"},
    {"Stone", "宝石"},
    {"Medal", "徽章"},
    {"Fire", "火"},
    {"Ice", "冰"},
    {"Light", "光"},
    {"Forest", "森"},
    {"Water", "水"},
    {"Shadow", "暗"},
    {"Spirit", "魂"},
    {"Fairy Slingshot", "妖精弹弓"},
    {"Fairy Bow", "妖精弓"},
    {"Fire Arrows", "火箭"},
    {"Ice Arrows", "冰箭"},
    {"Light Arrows", "光箭"},
    {"Fairy Ocarina", "妖精陶笛"},
    {"Ocarina of Time", "时之陶笛"},
    {"Bombs", "炸弹"},
    {"Deku Nuts", "德库坚果"},
    {"Deku Seeds", "德库种子"},
    {"Deku Sticks", "德库木棒"},
    {"Megaton Hammer", "巨力锤"},
    {"Nayru's Love", "娜露之爱"},
    {"Din's Fire", "汀之炎"},
    {"Farore's Wind", "法罗之风"},
    {"Silver Scale", "银鳞"},
    {"Golden Scale", "金鳞"},
    {"Kokiri's Emerald", "科吉里的翠玉"},
    {"Goron's Ruby", "哥隆的红玉"},
    {"Zora's Sapphire", "佐拉的蓝玉"},
    {"Forest Medallion", "森之徽章"},
    {"Fire Medallion", "火之徽章"},
    {"Water Medallion", "水之徽章"},
    {"Shadow Medallion", "暗之徽章"},
    {"Spirit Medallion", "魂之徽章"},
    {"Light Medallion", "光之徽章"},
    {"Gerudo Membership Card", "格鲁德会员卡"},
    {"Giant's Knife", "巨人的小刀"},
    {"Hover Boots", "浮空靴"},
    {"Iron Boots", "铁靴"},
    {"Silver Gauntlets", "银护手"},
    {"Golden Gauntlets", "金护手"},
    {"Zelda's Lullaby", "塞尔达的摇篮曲"},
    {"Epona's Song", "艾波娜之歌"},
    {"Saria's Song", "萨莉亚之歌"},
    {"Sun's Song", "太阳之歌"},
    {"Song of Time", "时之歌"},
    {"Scarecrow's Song", "稻草人之歌"},
    {"Minuet of Forest", "森之小步舞曲"},
    {"Bolero of Fire", "火之波丽露"},
    {"Serenade of Water", "水之小夜曲"},
    {"Nocturne of Shadow", "暗之夜曲"},
    {"Requiem of Spirit", "魂之安魂曲"},
    {"Prelude of Light", "光之前奏曲"},
    {"Deku Tree", "德库大树"},
    {"Dodongo's Cavern", "多多哥洞窟"},
    {"Jabu-Jabu's Belly", "加布加布大人腹中"},
    {"Ganon's Castle", "加农城堡"},
    {"got the {} - you got one too!", "拿到了{} —— 你也得到了一个！"},
    {"got the {} - you got them too!", "拿到了{} —— 你也得到了！"},
    {"got the {}", "拿到了{}"},
    {"found a Small Key ({})", "找到一把小钥匙（{}）"},
    {"got the map ({})", "拿到了地图（{}）"},
    {"got the compass ({})", "拿到了指南针（{}）"},
    {"got the Boss Key ({})", "拿到了 Boss 钥匙（{}）"},
    {"got a Heart Container", "得到一颗心之容器"},
    {"got a Gold Skulltula token ({})", "得到一枚金色骷髅蜘蛛徽章（{}）"},
    {"learned {}", "学会了{}"},
    {", the ", "、"},
    {", ", "，"},
    {" - you got one too!", " —— 你也得到了一个！"},
    {" - you got them too!", " —— 你也得到了！"},
    {" - your max health went up", " —— 最大生命值提升了"},
    {" - the group has {}", "—— 队伍现在有 {} 把"},
    {"{} opened a chest", "{} 打开了一个宝箱"},
    {"{} got the heart container for everyone", "{} 拿到了心之容器，人人有份"},
    {"Goron's Bracelet", "哥隆手环"},
    {"Child's Clothes", "小孩的衣服"},
    {"Amiibo Mask", "Amiibo 面具"},
    {"Ruto's Letter", "露多公主的信"},
    {"Arrows", "箭"},
    {"Small Quiver", "小箭袋"},
    {"Medium Quiver", "中箭袋"},
    {"Large Quiver", "大箭袋"},
    {"Small Bullet Bag", "小弹丸袋"},
    {"Medium Bullet Bag", "中弹丸袋"},
    {"Large Bullet Bag", "大弹丸袋"},
    {"Small Nut Bag", "小坚果袋"},
    {"Medium Nut Bag", "中坚果袋"},
    {"Large Nut Bag", "大坚果袋"},
    {"Small Stick Bag", "小木棒袋"},
    {"Medium Stick Bag", "中木棒袋"},
    {"Large Stick Bag", "大木棒袋"},
    {"Child's Wallet", "小孩钱包"},
    {"Adult's Wallet", "大人钱包"},
    {"Giant's Wallet", "巨人钱包"},
    {"Stone of Agony", "痛苦之石"},
    {"Alarm Cucco", "报警咕咕鸡"},
    {"Cojiro", "可吉罗"},
    {"Odd Mushroom", "奇怪蘑菇"},
    {"Odd Potion", "奇怪药水"},
    {"Scrub's Business Seed", "德库商人的种子"},
    {"Kokiri Boots", "科吉里靴"},
    {"Magic Meter", "魔法槽"},
    {"Double Magic Meter", "双层魔法槽"},
    {"Double Defense", "双层防御"},
    {"Amiibo", "Amiibo"},
    {"Co-op Settings", "联机设置"},
    {"Options", "选项"},
    {"Colours", "颜色"},
    {"2 players", "2 人"},
    {"Solo", "单人"},
    {"Locked: beat Ganon", "未解锁：击败加农"},
    {"Beat Ganon to unlock it: then play again with the hearts you had and tougher enemies.", "击败加农后解锁：之后可以用当时的心数重玩，敌人也更强。"},
    {"Solo: your own saves. Multiplayer: a separate set of saves for playing together (made from your solo saves the first time), so co-op progress never mixes with your own. When you join a friend from the title screen you play the host's save, copied beside your multiplayer saves; your saves are not touched. Switched on the title screen with no file loaded.", "单人：用你的存档。联机：独立的联机存档（首次由单人档生成），你自己的不受影响。"},
    {"Start a new file with this on: you keep your {} hearts, and enemies and bosses get 50% more life and 25% more damage for each level (up to NG+ {} now). In a game you host your level counts for everyone. Off: the game as it is.", "开启后新开档：保留 {} 颗心，每级敌人生命 +50%、伤害 +25%（最高 NG+ {}）。"},
    {"Press Leave, then join again.", "按「离开」，然后再加入一次。"},
    {"Press Leave.", "按「离开」。"},
    {"wrong join password", "加入密码不对"},
    {"this host asks for its join password on its own network too", "这个房主在自己的网络上也要加入密码"},
    {"wrong game build", "游戏版本不一致"},
    {"server full", "房间满了"},
    {"name taken", "名字被占了"},
    {"bad name", "名字不合法"},
    {"wrong protocol version", "协议版本不一致"},
    {"the host took you out of the game", "房主把你踢出了游戏"},
    {"the host banned you from this game", "房主在这个房间封禁了你"},
    // The refusal's full sentence (coop/net/src/client.cpp): the tab takes the part before ':'
    // (RefusedLine), and the chat writes the whole "refused: <reason>" line, so the sentence
    // itself has a line here too.
    {"wrong protocol version: this game and the server are different releases; run Update.bat in every kit, the host's too",
     "协议版本不一致：游戏和服务器不是同一版本；请在每份套件里都运行 Update.bat，房主的也要"},
    {"wrong join password: ask the host for it, then start Join.bat again and type it",
     "加入密码不对：向房主要密码，然后重新启动 Join.bat 输入"},
    {"this host asks for its join password on its own network too: type the password the host sent you, then join again",
     "这个房主在自己的网络上也要加入密码：输入房主发给你的密码，再加入一次"},
    {"the host took you out of the game: you can join again", "房主把你踢出了游戏：可以再加入"},
    {"the host banned you from this game: you cannot join it again until the host stops hosting",
     "房主在这个房间封禁了你：房主停止创建房间后，你才能再加入"},
    {"the server did not ask for the join password, so the game did not join it unencrypted (every session has a password and is encrypted): the host's server is an older build, or someone on the way answered for it",
     "服务器没有索取加入密码，所以游戏没有以未加密的方式连入（每个房间都有密码并且加密）：房主的服务器是旧版本，或者途中有程序替它应答了"},
    {"the host restarted its server (it has a new join password now): ask the host for the new invite, then start Join.bat again with it",
     "房主重启了服务器（现在有新的加入密码）：向房主要新的邀请，然后重新用新密码启动 Join.bat"},
    {"unknown reason", "未知原因"},
    {"{} items", "{} 件道具"},
    {"{} songs", "{} 首歌曲"},
    {"{} keys", "{} 把钥匙"},
    {"{} maps and compasses", "{} 份地图和指南针"},
    {"{} heart containers", "{} 颗心之容器"},
    {"{} tokens", "{} 枚徽章"},
    {"{} other things", "{} 样其他东西"},
    {"Your friend's game turned this one away: {}", "朋友的房间拒绝了这次加入：{}。"},
    // (public games, 0.11.8)
    {"Game", "游戏"},
    {"Private game", "私人游戏"},
    {"Public game", "公开游戏"},
    {"Official public game", "官方公开游戏"},
    {"Public games", "公开游戏"},
    {"Page", "页"},
    {"Turn the page", "翻页"},
    {"Left and Right (or A) turn the page of games.", "左右键（或A）翻到上一页或下一页的游戏。"},
    {"Public games ({})", "公开游戏（{}）"},
    {"Private game (the default): friends join with your code or room name and the password. Nobody else can join.", "私人游戏（默认）：朋友用你的代码或房间名加上密码加入。其他人无法加入。"},
    {"Public game: shows in Public games and anyone can join, no password. Only through the game list's server, so players never see your internet address. Kick or ban players from the Lobby tab. Players can change the shared progress of the save you host from.", "公开游戏：任何人无需密码可加入；只经列表服务器，看不到你的 IP。可在“大厅”踢人。"},
    {"Applies at your next Host: stop hosting, then start again.", "下次创建房间时生效：先停止，再重新创建。"},
    {"Your public game's name in Public games: 3 to 24 letters, digits, - or _. A ready one is offered; change it if you like.", "你的公开游戏的名字：3 到 24 个字母、数字、- 或 _，已给现成的一个，可改。"},
    {"Starts a public game on this PC: it shows in Public games, and anyone can join without a password.", "在这台电脑上开始公开游戏：它会显示在“公开游戏”中，任何人无需密码即可加入。"},
    {"No public games right now. Host one and choose Public game.", "现在没有公开游戏。创建一个，并选择“公开游戏”。"},
    {"Can't reach the game list. Check your internet connection, then press Refresh.", "无法连接游戏列表。请检查网络连接，然后按“刷新”。"},
    {"No network here. Check your internet connection, then press Refresh.", "这里没有网络。请检查网络连接，然后按“刷新”。"},
    {"The game list's server in Co-op Settings (Relay) is not right. Clear it to use the kit's own.", "联机设置中的游戏列表服务器（中转）不正确。清空它即可使用套件自带的。"},
    {"Needs the host's password", "需要房主的密码"},
    {"Needs an update: this game is newer than yours", "需要更新：这个游戏比你的版本新"},
    {"Another version: the host needs to update", "版本不同：房主需要更新"},
    {"Full", "已满"},
    {"Looking for public games...", "正在查找公开游戏……"},
    {"Refresh list", "刷新列表"},
    {"Press to join: no password needed.", "按下即可加入：无需密码。"},
    {"Press, then type the host's password.", "按下后输入房主的密码。"},
    {"Asks the game list again now.", "立即重新获取游戏列表。"},
    {"Asking the game list again...", "正在重新获取游戏列表……"},
    {"Type the host's password on the Multiplayer tab.", "请在“多人游戏”页输入房主的密码。"},
    {"This game needs the host's password. Type it, then Join.", "这个游戏需要房主的密码。输入后按“加入”。"},
    {"Connecting...", "连接中…"},
    {"In a session", "已在房间中"},
    {"Copy answer code", "复制邀请码"},
    {"Copy invite code", "复制邀请码"},
    {"Room: coming...", "房间：准备中…"},
    {"Session details", "房间详情"},
    {"Players (just you)", "人数：只有你"},
    {"A again: stop hosting", "再按A：停止开房"},
    {"A again: leave", "再按A：离开"},
    {"Leave (not in a session)", "离开（不在房间中）"},
    {"Players: coming...", "人数：读取中…"},
    {"Not in a session", "不在房间中"},
    {"Started with the game", "联机随游戏启动"},
    {"Restart the game to change it", "重启游戏才能更改"},
    {"In a session already", "已在房间中"},
    {"Turned away: Leave first", "被拒：先离开"},
    // menu-parity-0119: Co-op settings' host rows, and the pause tab's rows that had no line
    {"Approve joins", "入场审核"},
    {"Gold Skulltulas", "金色骷髅蜘蛛"},
    {"Shared", "共享"},
    {"Not shared", "不共享"},
    {"This game: Shared.", "本局：共享。"},
    {"This game: Not shared.", "本局：不共享。"},
    // The Gold Skulltulas row's help, joined (coop_pause_menu.cpp HostRuleLines).
    {"Applies at your next Host: stop hosting, then start again. This game: Shared.", "下次创建房间时生效：先停止，再重新创建。本局：共享。"},
    {"Your own setting for the next game you host; the game you are in keeps its host's. This game: Shared.",
     "你下次开房时使用的设置；当前所在的房间沿用房主的设置。本局：共享。"},
    {"Applies at your next Host: stop hosting, then start again. This game: Not shared.", "下次创建房间时生效：先停止，再重新创建。本局：不共享。"},
    {"Your own setting for the next game you host; the game you are in keeps its host's. This game: Not shared.",
     "你下次开房时使用的设置；当前所在的房间沿用房主的设置。本局：不共享。"},
    {"Shared: a kill drops the token in every game, and one pickup counts once for everyone. Applies at your next Host.", "共享：击败后每位玩家的游戏中都会掉落徽章，一人拾取即为所有人计数一次。下次开房时生效。"},
    {"Not shared: a race. Each player's Gold Skulltulas, tokens and count are their own. Applies at your next Host.", "不共享：竞速模式。每位玩家的金色骷髅蜘蛛、徽章和计数各自独立。下次开房时生效。"},
    {"PvP", "玩家互伤"},
    {"Down but not out", "倒地复活"},
    {"Bleed-out time", "倒地时限"},
    {"Revive hold", "复活按住"},
    {"Revive hearts", "复活心数"},
    {"Only the host changes this; it shows what the host chose.", "只有房主能更改此项；这里显示房主的选择。"},
    {"Your own setting for the next game you host; the game you are in keeps its host's.",
     "你下次开房时使用的设置；当前所在的房间沿用房主的设置。"},
    {"On: each player who asks to join waits until you let them in or refuse them (Let in on Your game, or /allow and /deny in the chat). Applies at your next Host.", "开启：申请加入的人要等你放行或拒绝（“你的房间”或聊天 /allow、/deny）。"},
    {"On: sword hits, arrows and other attacks hurt the other players too, both ways. In a game you host it changes at once for everyone (as /pvp on and /pvp off); else it is used at your next Host.", "开启：剑、箭等攻击也会伤到其他玩家，双向生效，开房即对所有人生效。"},
    {"Set while you host: these rules are the session's, and each game starts with them on.", "开房时设置：这些规则属于本次联机，每局开始时默认开启。"},
    {"On: a player who loses their last heart goes down and crawls instead of a Game Over, and another player holds A beside them to revive them (as /dbno on and /dbno off).", "开启：没心的玩家倒地爬行而非死亡，他人在旁按住 A 救起。对全房间生效。"},
    {"How long a downed player has before the Game Over if nobody revives them (10 to 240 seconds, as /dbno time).", "倒地的玩家无人复活时，距离游戏结束的时间（10到240秒，同 /dbno time）。"},
    {"How long A is held beside a downed player to revive them (0.5 to 10 seconds, as /dbno hold).", "在倒地玩家旁边按住A复活所需的时间（0.5到10秒，同 /dbno hold）。"},
    {"The hearts a revived player gets back (0.5 to 20, as /dbno hearts).", "被复活的玩家恢复的心数（0.5到20，同 /dbno hearts）。"},
    {"Sent: the chat says what changed.", "已发送：聊天会说明改了什么。"},
    {"Hosting: open Your game", "开房中：打开你的房间"},
    {"Password: if it asks", "密码：如需要"},
    {"Password: ", "密码："},   // (the Join view's password field while typed, still empty)
    {"Turned away: why", "被拒：原因"},
    {"Join this game", "加入这个游戏"},
    {"They left the session", "他离开了房间"},
    {"This is you", "这是你"},
    {"Hear their voice again", "恢复他的语音"},
    {"Mute their voice (you)", "屏蔽他的语音（自己）"},
    {"Show their chat again", "恢复他的聊天"},
    {"Mute their chat (you)", "屏蔽他的聊天（自己）"},
    {"Host controls", "房主管理"},
    {"Unmute voice for all", "全房恢复语音"},
    {"Mute voice for all", "全房屏蔽语音"},
    {"Unmute chat for all", "全房恢复聊天"},
    {"Mute chat for all", "全房屏蔽聊天"},
    {"Nobody asks to join", "没人申请加入"},
    {"Paste answer code", "粘贴邀请码"},
    {"Paste code and join", "粘贴邀请码并加入"},
    {"A to type its name", "按A输入名字"},
    {"Join this room", "加入这个房间"},
    {"Join room: no relay set", "加入房间：未设中转"},
    {"Join the last game again", "再次加入上次的房间"},
    {"Show join password", "显示加入密码"},
    {"Copy network address", "复制同一网络那一行"},
    {"Copy VPN address", "复制 VPN 那一行"},
    {"Host again", "重新开房"},
    {"Waiting for the host", "等待房主"},
    {"Password: A to type it", "密码：按A输入"},
    {"Room: A to type its name", "房间：按A输入名字"},
    {"Room: {}", "房间：{}"},
    {"Copy room: {}", "复制房间：{}"},
    {"Players ({})", "人数：{}"},
    {"Let in {}", "放行 {}"},
    {"Let in {} (+{})", "放行 {}（+{}）"},
    {"More players ({}/{})", "更多玩家（{}/{}）"},
    {"Local games ({})", "本机房间（{}）"},
    {"Online games ({})", "在线房间（{}）"},
    {"Next page ({}/{})", "下一页（{}/{}）"},
    {"Password: {}", "密码：{}"},
    {"Teleport to {}", "传送到 {}"},
    {"Kick {}", "踢出 {}"},
    {"A again: kick {}", "再按A：踢出 {}"},
    {"A again: ban {}", "再按A：封禁 {}"},
    {"Refuse {}", "拒绝 {}"},
    {"+{} more ask", "还有 {} 人申请"},
    {"Join {}", "加入 {}"},
    {"Joined {}", "已加入 {}"},
    {"With {}", "与 {}"},
    {"teleport: {} is busy (loading, a cutscene, a talk or in the air); try again soon", "传送：{} 正忙（读盘、过场、对话或空中）；稍后再试"},
    {"teleport: {} said no", "传送：{} 拒绝了"},
    {"teleport: {} is in a boss fight; no teleport there", "传送：{} 正在打 BOSS；那里不能传送"},
    {"teleport: {} is not in the game", "传送：{} 不在游戏里"},
    {"teleport: {} refused (reason {})", "传送：{} 拒绝了（原因 {}）"},
    {"The host only, when a player asks to join (approve_joins = on in coop-options.ini): lets them in (the one who asked first, or by name). Add always to let them in without asking until you stop hosting.", "仅房主：有玩家申请时（approve_joins = on）放行或拒绝；加 always 免再问。"},
    {"The host only: turns away the player who asks to join. Add always to keep them out until you stop hosting.", "仅房主：拒绝申请加入的玩家。加 always 则直到你停止开房都把他挡在外面。"},
    {"The host's save is coming: load a save once the chat says Success.", "房主的存档马上到：等聊天显示 Success 再载入存档。"},
    {"You joined with a file loaded: the host's save is coming. To play from the host's progress, go back to the title and load a save once the chat says Success.", "你带着存档加入：房主的存档马上到。想用房主进度，回标题等 Success 再载入。"},
    {"The host's save came, but this game could not switch to it (see the log): play your own save.", "房主的存档到了，但这个游戏切不过去（见日志）：先玩你自己的存档。"},
    {"The host's save could not be written (see the log): play your own save.", "房主的存档写不进去（见日志）：先玩你自己的存档。"},
    {"The host's save came damaged; it is sent again after the host's next save.", "房主的存档到了但已损坏；房主下次存档后会重发。"},
    {"The host's save could not be read (see the log): play your own save, or join again.", "房主的存档读不出来（见日志）：先玩你自己的存档，或重新加入。"},
    {"With {} players", "与 {} 人"},
    {"With {} player", "与 {} 人"},
    {"Looking for games...", "正在找房间…"},
    {"Play in a friend's game or a public game. You play on their save.", "加入朋友的房间或公开房间。你在他们的存档里游玩。"},
    {"Start a game on this PC; your friends join it. They play on your save.", "在这台电脑上创建房间，朋友加入。他们在你的存档里游玩。"},
    {"Your name, voice, chat key, controller, map.", "你的名字、语音、聊天键、手柄、地图。"},
    {"Back to the title.", "返回标题画面。"},
    {"Joins the last game you were in, with the same code, while your friend still hosts it.", "用同一个邀请码加入你上次所在的房间（朋友还开着的话）。"},
    {"Public", "公开"},
    {"Private", "私人"},
    {"Public, password", "公开，需密码"},
    {"Who can join", "谁能加入"},
    {"Code", "邀请码"},
    {"Press again", "再按一次"},
    {"Enter a code or address", "输入邀请码或地址"},
    {"Paste a code", "粘贴邀请码"},
    {"Type an address", "输入地址"},
    {"A: Join   B: Back   Y: Refresh", "A：加入   B：返回   Y：刷新"},
    {"A friend's code, or a room name, IP or PC name.   B: Back   Y: Refresh", "朋友的邀请码，或房间名、IP 或电脑名。   B：返回   Y：刷新"},
    {"The host sees it on their Hosting screen. Type it with the on-screen keys, or on the keyboard.", "房主会在他的开房界面看到它。用“字母”输入，或用键盘。"},
    {"Joins the game with this password.", "用这个密码加入房间。"},
    {"Your friend sees the code on their Host screen. Copy it, then press A here.", "朋友会在他的开房界面看到邀请码。复制后在这里按 A。"},
    {"A room name, an IP address or a PC name, typed with the on-screen keys or on the keyboard.", "房间名、IP 地址或电脑名，用“字母”输入或用键盘。"},
    {"The host's join password, if their game has one.", "房主的加入密码（如果他的房间设了的话）。"},
    {"Paste a code or type an address first.", "请先粘贴邀请码或输入地址。"},
    {"Private: friends join with the code you send. Public: listed in Join a game.", "私人：朋友用你发的邀请码加入。公开：显示在“加入房间”里。"},
    {"Your game's name in Join a game: 3 to 24 letters, digits, - or _.", "你的房间在“加入房间”里的名称：3 到 24 个字母、数字、- 或 _。"},
    {"You are in a friend's game: leave it first (Join a game).", "你在朋友的房间里：请先离开（“加入房间”）。"},
    {"Starts your game on this PC. They play on your save.", "在这台电脑上开房。他们在你的存档里游玩。"},
    {"Room  {}", "房间  {}"},
    {"Page {}/{}", "第 {}/{} 页"},
    {"Your friend types it after picking your game. A shows it.", "朋友选了你的房间后输入它。按 A 显示。"},
    {"For friends on your home network: copies one line they paste in Enter a code.", "给同一家庭网络的朋友：复制一行，他在“输入邀请码或地址”里粘贴。"},
    {"Only when your friend's game shows an answer code: copy it, then press A here.", "只在朋友的房间显示回复码时用：复制后在这里按 A。"},
    {"Ends your game for everyone in it. Back keeps it going.", "为房里所有人结束房间。“返回”则继续开着。"},
    {"Not started with Start Squadala: close the game and start the kit with Start Squadala.", "未通过 Start Squadala 启动：请关闭游戏，用 Start Squadala 启动工具包。"},
    {"Asking the relay...", "正在询问中转…"},
    {"No network here", "这里没有网络"},
    {"No relay set", "未设中转"},
    {"Go back to the title screen first: the saves switch there.", "先回标题画面：存档是在那里切换的。"},
    {"Leave the multiplayer game first: the saves switch with no session.", "先离开联机房间：不在房间时才切换存档。"},
    {"Multiplayer saves: load a save to play them.", "联机存档：载入一个存档来玩。"},
    {"Solo saves: load a save to play them.", "单人存档：载入一个存档来玩。"},
    {"Multiplayer saves.", "联机存档。"},
    {"Solo saves.", "单人存档。"},
    {"Saves can only be switched in this game's own menu.", "存档只能在本游戏自己的菜单里切换。"},
    {"The game has not opened its saves yet.", "游戏还没打开存档。"},
    {"The multiplayer saves could not be made (see the log).", "建不了联机存档（见日志）。"},
    {"The saves could not be switched (see the log).", "存档切换不了（见日志）。"},
    {"Resync from host: only a guest in a session can ask for the host's save.", "重新获取房主存档：只有在房间里的客人能要。"},
    {"Resync from host: the host's save is already on its way.", "重新获取房主存档：房主的存档已经在路上。"},
    {"Resync from host: the host's save is coming. Go back to the title and load it once the chat says Success.", "重新获取房主存档：房主的存档马上到。回标题画面，等聊天显示 Success 再载入。"},
    {"Resync from host: the host's save is coming. Load a save once the chat says Success.", "重新获取房主存档：房主的存档马上到。等聊天显示 Success 再载入存档。"},
    {"Resync from host: this game cannot switch its save folder (see the log).", "重新获取房主存档：这个游戏切不了存档目录（见日志）。"},
    {"Co-op did not start.", "联机没有启动。"},
    {"Co-op came with the game's start: start the game again to change it.", "联机是随游戏启动的：想改就重启游戏。"},
    {"Copy your friend's code first, then choose Paste code and join.", "先复制朋友的邀请码，再选「粘贴邀请码并加入」。"},
    {"No last game to join again: paste your friend's code.", "没有上次的房间可回：粘贴朋友的邀请码。"},
    {"That answer code was taken.", "已接受邀请码。"},
    {"The server is not up yet", "服务器还没起来"},
    {"No VPN address found", "找不到 VPN 地址"},
    {"No network address found", "找不到网络地址"},
    {"No relay is set in coop-options.ini (relay = ...), so a room name has nowhere to be found. Ask your host for their whole room@relay line and paste it.", "coop-options.ini 没设中转（relay = ...），房名找不到。向房主要 room@relay 整行。"},
    {"The clipboard could not be read: no clipboard tool. Press Ctrl+V while typing, install wl-clipboard (Wayland) or xclip (X11), or type the code.", "读不了剪贴板：装 wl-clipboard（Wayland）或 xclip（X11），或打字时按 Ctrl+V。"},
    {"The clipboard could not be read: no clipboard tool. Press Ctrl+V here, or install wl-clipboard (Wayland) or xclip (X11), then press this again.", "读不了剪贴板：装 wl-clipboard（Wayland）或 xclip（X11），或在此按 Ctrl+V。"},
    {"No clipboard here", "这里没有剪贴板"},
    {"The host's progress did not finish arriving. If keys or dungeon items look wrong, use Resync from host in the Lobby tab.", "房主的进度没传完。钥匙或迷宫道具不对的话，在大厅页用「重新获取房主存档」。"},
    {"Co-op: {} player", "联机：{} 人"},
    {"Co-op: {} players", "联机：{} 人"},
    {"Other version", "版本不同"},
    {"The answer code was taken.", "已接受邀请码。"},
    {"The clipboard could not be read: copy the text again, then Paste.", "读不了剪贴板：重新复制文本，再按「粘贴」。"},
    {"The clipboard has no text.", "剪贴板里没有文字。"},
    {"The clipboard has no text this setting can take.", "剪贴板里没有这项设置能用的文字。"},
    {"No room left in this field.", "这一栏放不下了。"},
    {"That is not a value this setting can have.", "这项设置不接受这个值。"},
    {"teleport: that is you", "传送：那就是你"},
    {"teleport: nobody else is here", "传送：这里没有别人"},
    {"teleport: could not move Link (no Link yet, or boss rooms are off: LICHII_COOP_BOSS=0)", "传送：没能移动林克（还没有林克，或关了 BOSS 房间：LICHII_COOP_BOSS=0）"},
    {"teleport: the game did not start the map change; stand on firm ground (not in the air or the water) and type /teleport again", "传送：游戏没有开始换地图；站在实地上（别在空中或水里）再输一次 /teleport"},
    {"The text was longer than this setting takes ({}): the end was left out.", "文本比这项设置能放的长（{}）：末尾被截掉了。"},
    {"That text is longer than this setting takes ({}): nothing was changed.", "文本比这项设置能放的长（{}）：没有改动。"},
    {"Microphone", "麦克风"},
    {"New Game+", "新游戏+"},
    {"Saves", "存档"},
    {"New Game+ off.", "新游戏+：关"},
    {"New Game+ {}: start a new file to play it (your hearts carry over).", "新游戏+ {}：开个新存档才能玩（心数会带过去）。"},
    {"Left and Right: less or more of it, {} a press (0 to 255).", "左右键：调小或调大，每按一次 {}（0 到 255）。"},
    {"The microphone your voice is recorded from. Default: the one Longshot's Insert menu chooses (Gameplay: Microphone), the Ocarina's too. Left and Right go through the microphones plugged in now. One unplugged: the others hear nothing until it is back.", "录音用的麦克风。默认跟随游戏设置的麦克风；陶笛也用它。左右键试选。"},
    // (0.11.8's screens, DrHammer79's PR #308: the Multiplayer page, co-op's menu, the Original game switch)
    {"Co-op failed", "联机失败"},
    {"Turned away", "被拒"},
    {"Starting to host...", "正在开房…"},
    {"Browse games", "浏览房间"},
    {"Let in: answer code", "放行：回应码"},
    {"Settings and look", "设置与外观"},
    {"Click again to stop", "再点一次停止"},
    {"Click again to leave", "再点一次离开"},
    {"Hosting: {}", "房间中：{}"},
    {"just you", "只有你"},
    {"This network", "本网络"},
    {"Search: A to type", "搜索：按A输入"},
    {"Room or IP: A to type", "房间或IP：按A输入"},
    {"A to type", "按A输入"},
    {"Hide join password", "隐藏加入密码"},
    {"Change join password", "更改加入密码"},
    {"Not hosting", "没在开房"},
    {"Could not start", "没能开始"},
    {"Refresh", "刷新"},
    {"None match the search or Show", "没有符合搜索或“显示”的房间"},
    {"No relay set: A to type one", "未设中转：按A输入"},
    {"Online", "在线"},
    {"Forward the port to this PC", "把端口转发到这台电脑"},
    {"Only this network can join", "只有本网络能加入"},
    {"Strict router: try a relay", "路由器严格：试试中转"},
    {"Room", "房间"},
    {"Invite code", "邀请码"},
    {"Coming...", "即将生成…"},
    {"Players in", "已加入人数"},
    {"None", "无"},
    {"Hidden", "已隐藏"},
    {"Asking to join", "申请加入"},
    {"List my room", "公开列出我的房间"},
    {"Auto-rejoin", "自动重连"},
    {"Trying...", "重试中…"},
    {"Release", "版本"},
    {"Join password", "加入密码"},
    {"New join password", "新的加入密码"},
    {"Relay", "中转"},
    {"Search", "搜索"},
    {"Your room name", "你的房间名"},
    {"Room name", "房间名"},
    {"Letter", "字母"},
    {"Delete", "删除"},
    {"Space", "空格"},
    {"Open games", "可加入的房间"},
    {"This version", "同一版本"},
    {"All games", "全部房间"},
    {"Most players", "人多的在前"},
    {"Fewest players", "人少的在前"},
    {"Name", "按名称"},
    {"Your join password: friends type it with your room name or address. A shows it in groups of five, A again hides it. Share it in DMs only.", "你的加入密码：朋友输入房间名或地址时一起填。按A五字一组显示，再按隐藏。"},
    {"Allow", "放行"},
    {"Refuse", "拒绝"},
    {"A new join password, typed on the keyboard; Enter gives it to your game. Players who join from now on need it; players already in stay. No spaces, at most 128 characters.", "新加入密码，键盘输入后回车。之后加入的人需要它；不能有空格，最多 128 字符。"},
    {"In your friend's game", "在朋友的房间里"},
    {"Joining your friend's game", "正在加入朋友的房间"},
    {"Lists the games on this network and the public rooms on your relay, with a search. Pick one and its room or address is filled in below.", "列出本网络的房间和中转上的公开房间，可搜索；选中即填入下面。"},
    {"Room or address", "房间或地址"},
    {"The host's room name (found through your relay, Settings > Relay) or their IP address or PC name. A name without a dot is tried as a PC on your network first, then as a room. Copied an invite code or address? Press this: it is pasted.", "房主的房间名或 IP 地址、电脑名。不带点的名字先按本网络的电脑来找。"},
    {"The host's join password: they see it on their Multiplayer page (Hosting, Join password).", "房主的加入密码：房主在自己的联机页能看到（房间已开，加入密码）。"},
    {"Type the room name or address first.", "先输入房间名或地址。"},
    {"List", "列表"},
    {"Online: the public rooms on your relay (Settings > Relay). This network: the games hosted in your home.", "在线：你的中转上的公开房间（设置 > 中转）。本网络：你家里开的房间。"},
    {"Only the games whose name, or whose host's name, holds these letters.", "只显示名称或房主名字里含有这些字的房间。"},
    {"Show", "显示"},
    {"All games; only the ones you can join (your version, room for one more); or every game of your version.", "全部房间；只显示你能加入的（同一版本，还有空位）；或同一版本的全部房间。"},
    {"Sort", "排序"},
    {"The most players first, the fewest first, or by name.", "人多的在前、人少的在前，或按名称。"},
    {"Ask again", "重新获取"},
    {"Asks the relay for its public rooms again.", "重新向中转获取公开房间。"},
    {"Forgets the games heard and listens again: the ones still hosting come back within 2 seconds.", "忘掉已发现的房间并重新监听：仍在开的房间 2 秒内会回来。"},
    {"Fills in the Join page with this game: then Join (with its password, if it asks one).", "把这个房间填进加入页：然后按加入（如果要密码就输入）。"},
    {"This game is full, or runs another version of co-op.", "这个房间满了，或者用的是另一个联机版本。"},
    {"The relay that finds rooms by name and lists public rooms. Squadala's own is built in; type another (host or host:port) to use it instead. Cleared: Squadala's again. A change while you host applies at your next Host.", "按名称找房间、列出公开房间的中转。清空用套件内置的；也可填 主机 或 主机:端口。"},
    {"Your room's name on the relay when you host: 3 to 24 letters, digits, - or _. Friends type it to join. Empty: a join code instead. A change while you host applies at your next Host.", "开房时房间在中转上的名称：3 到 24 个字母、数字、- 或 _。留空则用邀请码。"},
    {"When you host with a room name, the room shows on your relay's public list (Browse games), so players can pick it. Never your join password. Off: only players who know the name find it.", "开房时房间列进中转的公开列表，玩家可选中加入；加入密码绝不会公开。"},
    {"Joins your last friend's game again by itself: a few seconds after the game starts, and when the connection drops without you leaving. Off: you join again yourself.", "自动重进上次朋友的房间：启动几秒后、以及没离开却断线时。关闭则手动。"},
    {"Damage taken", "受到伤害"},
    {"How much of an enemy's hit your own Link takes. Only yours: nobody else changes.", "你的林克受到敌人攻击时承受多少。只影响你自己。"},
    {"Saves, New Game+, the original game, Auto-rejoin and Damage taken.", "存档、New Game+、原版游戏、自动重连和受到伤害。"},
    {"Password on this network", "本网络要密码"},
    {"Not needed", "不需要"},
    {"Needed", "需要"},
    {"Not needed: when you host, players from a private address join without the join password. Only on a network you trust: a tunnel, a VPN or a port forward can bring others in that way.", "不需要：内网玩家不加密码即可加入。只在你信任的网络用（VPN/端口转发也算）。"},
    {"Original game", "原版游戏"},
    {"From the next start, the game as it came: co-op, the pause menu's extra pages and buttons, Link's look, the co-op pack and code mods (Save Profiles) all off. Your saves are not touched. This switch stays in the F1 menu to turn it back.", "下次启动起，联机与附加项全部关闭，游戏回到原样；存档不受影响，F1 里可改回。"},
    {"Relay: host or host:port (letters, digits, . and -; a port from 1 to 65535). It was not changed.", "中转：主机或 主机:端口（字母、数字、. 和 -；端口 1 到 65535）。没有改动。"},
    {"Room name: 3 to 24 letters, digits, - or _. It was not changed.", "房间名：3 到 24 个字母、数字、- 或 _。没有改动。"},
    {"Nothing to paste: copy the room name or address first. You can also type it.", "没有可粘贴的：先复制房间名或地址。也可以直接输入。"},
    {"The name the other players see over your Link and in the chat: 1 to 16 characters.", "其他玩家在你的林克头上和聊天里看到的名字：1 到 16 个字符。"},
    {"Start the game again to finish: {}", "重启游戏即可完成：{}"},
    {"it comes back as the original game.", "它会以原版游戏回来。"},
    {"co-op and its extras come back.", "联机和附加功能会回来。"},
    {"Co-op, its menus, Link's look, the pack and mods are all off.", "联机、它的菜单、林克的外观、资源包和模组全部关闭。"},
    {"Co-op and its extras are on.", "联机和附加功能已开启。"},
    {"Turn it off and start the game again to have co-op and the extras back.", "关掉它并重启游戏，联机和附加功能就会回来。"},
    {"Everything this kit adds stays off: the game plays as it came. Your saves are not touched.", "这个套件加的东西全部关闭：游戏按原样运行。你的存档不受影响。"},
    {"It counts from the next start.", "从下次启动起生效。"},
    {"Co-op stopped", "联机已停止"},
    {"You cannot join that game again.", "你不能再加入那个房间。"},
    {"Check the room and the join password, then Join again.", "检查房间和加入密码，然后重新加入。"},
    {"New join password: players who join from now on need it.", "新的加入密码：之后加入的玩家需要它。"},
    {"The join password was not changed.", "加入密码没有改动。"},
    {"Not sent: co-op is not connected.", "没有发送：联机未连接。"},
    {"No game found on this network. Pick one in Browse games, or host one.", "本网络没有找到房间。在“浏览房间”里选一个，或者自己开房。"},
    {"Host or Join to play together again.", "开房或加入，就能再一起玩。"},
    {"VPN line", "VPN 那一行"},
    {"network line", "同一网络那一行"},
    {"Search: {}", "搜索：{}"},
    {"Show: {}", "显示：{}"},
    {"Sort: {}", "排序：{}"},
    {"Room or IP: {}", "房间或IP：{}"},
    {"To: {}", "目标：{}"},
    {"Again: kick {}", "再点：踢出 {}"},
    {"Again: ban {}", "再点：封禁 {}"},
    {"Join (port {})", "加入（端口 {}）"},
    {"Forward UDP {} to this PC", "把 UDP {} 转发到这台电脑"},
    {"This network ({})", "本网络（{}）"},
    {"Turns {} away, as /deny in the chat does. They can ask again.", "拒绝 {}，和聊天里的 /deny 一样。对方可以再申请。"},
    {"{} asks to join your game. Lets them in, as /allow in the chat does.", "{} 申请加入你的游戏。放行，和聊天里的 /allow 一样。"},
    {"{} asks to join your game.", "{} 申请加入你的游戏。"},
    {"Turns {} away. They can ask again.", "拒绝 {}。对方可以再申请。"},
    {"{} asks for a password", "{} 需要密码"},
    {"NG+ {}", "NG+ {}"},
    {"Could not write {}.", "写不了 {}。"},
    {"Turned away: {}", "被拒：{}"},
    {"Your name is in use in that game: joined with{} after it.", "你的名字在那个房间里已被使用：已在后面加上{}加入。"},
    {"Letting {} in.", "正在放行 {}。"},
    {"{} was turned away.", "已拒绝 {}。"},
    {"No {} yet", "还没有 {}"},
    {"Copied the {}", "已复制 {}"},
    {"Joining {}...", "正在加入 {}…"},
    {"Pasted: {} characters.", "已粘贴：{} 个字符。"},
    {"Letter: < {} >", "字母：< {} >"},
    {"No PC called {} was found. To join a room by its name, set a relay first: Co-op Settings, Relay. Or type the host's IP address.", "没找到叫 {} 的电脑。按名加入需先设中转（联机设置 > 中转），或填房主 IP。"},
    {"Room {}: friends type it in Join a game (IP address), with your join password.", "房间 {}：朋友在“加入房间”（IP 地址）里输入它，再加上你的加入密码。"},
    // (0.11.9, ui-tabs: the - menu tabs, Customize Eyes and Hair, the colour mixer)
    {"Eyes", "眼睛"},
    {"Hair", "头发"},
    {"The colour of the eyes, on your Link and seen by the other players.", "眼睛的颜色，在你的林克身上，其他玩家也看得到。"},
    {"The colour of the hair and the brows, on your Link and seen by the other players.", "头发和眉毛的颜色，在你的林克身上，其他玩家也看得到。"},
    {"Link", "林克"},
    {"Shields", "盾牌"},
    {"Swords", "剑"},
    {"Boots and gauntlets", "靴子与护手"},
    {"Cap Trim", "帽子饰边"},
    {"Eye Colour", "眼睛颜色"},
    {"Hair Colour", "头发颜色"},
    // (npc-customize: a Character Select character's own Customize page)
    {"Character", "角色"},
    {"Clothing Colour", "衣服颜色"},
    {"Clothing Colour 2", "衣服颜色 2"},
    {"Clothing Colour 3", "衣服颜色 3"},
    {"Equipment", "装备"},
    {"Shown", "显示"},
    {"Left and Right change it.", "左右键切换。"},
    {"The colour of your character's hair and brows. The other players see it too.", "你的角色的头发和眉毛的颜色，其他玩家也看得到。"},
    {"The colour of your character's eyes. The other players see it too.", "你的角色的眼睛的颜色，其他玩家也看得到。"},
    {"A part of your character's clothes, in one of seven colours. The other players see it too.", "你的角色衣服的一部分，七种颜色之一，其他玩家也看得到。"},
    {"Your character's sword, shield and other gear shown or hidden.", "显示或隐藏你的角色的剑、盾牌和其他装备。"},
    {"Hylian Shield Frame", "海利亚之盾边框"},
    {"Y: page", "Y：翻页"},   // (Character Select's Customize screen's title, more than one page)
    {"A: Fine-tune", "A：调色"},
    {"Master Sword Hilt", "大师之剑剑柄"},
    {"Hue", "色相"},
    {"Saturation", "饱和度"},
    {"Brightness", "亮度"},
    {"Customize", "自定义"},
    {"This character has no colour options", "这个角色没有颜色选项"},
    {"Link's colours are not on this page: press L until the Characters tab (the first tab of the - menu), pick Link, then Customize.", "林克的颜色不在这一页：按L直到“角色”标签页（-菜单的第一个标签页），选择林克，然后选择“自定义”。"},
    {"Characters tab", "角色标签页"},
    {"Left and Right try the colours; A picks any colour of your own.", "左右键试颜色；按A自己调任意颜色。"},
    {"Left and Right try the colours; Confirm picks any colour of your own. Your Link wears it when you close the menu. The other players see your gear in this colour, and your tunic in the nearest of the ten tunic colours.", "左右键试色；确认自定任意颜色，关菜单即穿上。装备用此色，衣服取最接近的十色之一。"},
    {"{} degrees", "{} 度"},
    {"Left and Right: round the colour wheel, {} degrees a press (red, yellow, green, cyan, blue, magenta, red).", "左右键：沿色轮转动，每按一次 {} 度（红、黄、绿、青、蓝、品红、红）。"},
    {"Left and Right: from grey (0%) to the full colour (100%), {}% a press.", "左右键：从灰色（0%）到全彩（100%），每按一次 {}%。"},
    {"Left and Right: from black (0%) to the brightest (100%), {}% a press.", "左右键：从黑色（0%）到最亮（100%），每按一次 {}%。"},
    {"{} (page {} of {})", "{}（第 {}/{} 页）"},
    {"Your game", "你的房间"},
    {"Your game: {} asks", "你的房间：{} 申请加入"},
    {"Your game: {} ask", "你的房间：{} 人申请加入"},
    {"Find a game", "找房间"},
    {"Co-op failed: why", "联机失败：原因"},
    {"Co-op settings", "联机设置"},
    {"Leave your game first", "先离开：加入"},
    {"Host settings", "房间设置"},
    {"{} (host)", "{}（房主）"},
    {"Graphics", "画面"},
    {"Audio", "声音"},
    {"Gameplay", "游戏"},
    {"Controls", "操作"},
    {"Motion", "体感"},
    {"Debug", "调试"},
    // Difficulty in Co-op settings, /difficulty and the Commands page's new lines (row 226)
    {"Difficulty", "难度"},
    {"Automatic", "自动"},
    {"Enemy life", "敌人生命"},
    {"Enemy damage", "敌人伤害"},
    {"Enemies", "敌人数量"},
    {"Level", "难度等级"},
    {"Scale with players", "随人数提升"},
    {"On: the level grows as more players join. Off: the level's own values, whoever joins or leaves.", "开：人越多，难度越高。关：固定为所选难度，不随人数变化。"},
    {"Only the host can change it.", "只有房主能更改。"},
    {"For everyone in your game: enemies' life, the damage they deal and how many there are. Easy, Normal, Hard or Custom (your own values). Also /difficulty in the chat.", "对全房间生效：敌人生命、伤害和数量。简单、普通、困难或自定义（自己设数值）。也可在聊天里用 /difficulty。"},
    {"For the game you host: everyone plays with it from the start, and the game lists show it. Easy, Normal, Hard or Custom (your own values). Playing alone, enemies are as in the game.", "用于你开的房间：大家从一开始就按它玩，房间列表会显示。简单、普通、困难或自定义（自己设数值）。单人游玩时敌人和原版一样。"},
    {"How much life enemies have: 25% to 500% of the game's, in steps of 25.", "敌人的生命：游戏原本的 25% 到 500%，每次 25。"},
    {"How much damage enemies deal to players: 25% to 400% of the game's, in steps of 25.", "敌人对玩家造成的伤害：游戏原本的 25% 到 400%，每次 25。"},
    {"Boss life", "BOSS 生命"},
    {"Boss damage", "BOSS 伤害"},
    {"How much life bosses have: 25% to 500%. It follows Enemy life while the two are the same.", "BOSS 的生命：25% 到 500%。和敌人生命相同时会跟着它变。"},
    {"How much damage bosses deal: 25% to 400%. It follows Enemy damage while the two are the same.", "BOSS 造成的伤害：25% 到 400%。和敌人伤害相同时会跟着它变。"},
    {"In force: enemies", "当前：敌人"},
    {"In force: bosses", "当前：BOSS"},
    {"Enemy life / damage now.", "当前敌人的生命 / 伤害。"},
    {"Boss life / damage now. A boss fight keeps the values it had at the boss's first hit.", "当前 BOSS 的生命 / 伤害。BOSS 战沿用第一次打中 BOSS 时的数值。"},
    {"Custom values", "自定义数值"},
    {"Your own values: enemy life, damage and number, and boss life and damage.", "自己设数值：敌人的生命、伤害和数量，以及 BOSS 的生命和伤害。"},
    {"How many enemies: 100% is the game's, 200% one more beside each, up to 300%, in steps of 25.", "敌人数量：100% 是游戏原本的，200% 每个旁边多一个，最多 300%，每次 25。"},
    {"This game's server does not say a difficulty: enemies as in the game.", "这个房间的服务器没有给出难度：敌人和原版一样。"},
    {"Only the host can change the difficulty, while hosting.", "只有正在开房的房主能更改难度。"},
    {"Says the down-but-not-out rules in this game: on or off, the bleed-out time, the revive hold and the hearts a revived player gets.", "显示这个房间的倒地规则：开或关、倒地等待时间、救起要按住多久、被救起的玩家得到几颗心。"},
    {"The host only: on, a player out of hearts goes down and another player can revive them; off, the game's own death. For everyone.", "仅房主：开启则没心的玩家倒地可被救起；关闭按原版死亡。对所有人。"},
    {"The host only: how long a downed player waits for a revive, 10 to 240 seconds.", "仅房主：倒地的玩家等待救起的时间，10 到 240 秒。"},
    {"The host only: how long A is held to revive, 0.5 to 10 seconds (halves allowed).", "仅房主：救起时要按住 A 多久，0.5 到 10 秒（可以用半秒）。"},
    {"The host only: the hearts a revived player gets (halves allowed).", "仅房主：被救起的玩家得到几颗心（可以用半颗）。"},
    {"Says the difficulty in this game: enemies' life, the damage they deal and how many there are.", "显示这个房间的难度：敌人的生命、造成的伤害和数量。"},
    {"The host only: easy, normal or hard, for everyone; /difficulty scale on or off: whether it grows with the players. The same as Difficulty in Co-op settings while you host.", "仅房主：easy、normal、hard，对所有人生效；/difficulty scale on 或 off：是否随人数变难。"},
    {"The host only: your own values in percent: life 25 to 500, damage 25 to 400, enemies 100 to 300, in steps of 25.", "仅房主：你自己的百分比数值：生命 25 到 500，伤害 25 到 400，敌人数量 100 到 300，每次 25。"},
    {"difficulty: the server has not said it yet", "难度：服务器还没有给出"},
    {"difficulty: only the host can change it", "难度：只有房主能更改"},
    {"difficulty: /difficulty auto, easy, normal or hard, /difficulty scale on or off, or /difficulty custom <life> <damage> <enemies> (life 25-500, damage 25-400, enemies 100-300, steps of 25)", "难度：/difficulty auto、easy、normal 或 hard，/difficulty scale on 或 off，或 /difficulty custom <生命> <伤害> <敌人数量>（生命 25-500，伤害 25-400，敌人数量 100-300，每次 25）"},
    // The help of every co-op row the - page shows (help-lines, 0.11.10)
    {"Co-op's own menu: what co-op is doing now, with Host, Join, Stop and Leave.",
     "联机自己的菜单：当前状态，以及创建、加入、停止、离开。"},
    {"Copies your game's room name or code. Send it to your friends so they can join.",
     "复制你房间的名称或邀请码，发给朋友就能加入。"},
    {"Lets in the first player who asks to join your game.",
     "让第一个请求加入的玩家进入你的房间。"},
    {"Starts hosting a game on this PC now. Your friends play on your save.",
     "现在在这台电脑上开房。朋友用你的存档游玩。"},
    {"Leaves the game, or stops hosting yours. Press A again to confirm.",
     "离开房间，或停止你的房间。再按一次 A 确认。"},
    {"Pastes the answer code a friend sent you back, so they can come in.",
     "粘贴朋友发回的应答码，让他进入。"},
    {"Copies this game's answer code. Send it to the host so they can let you in.",
     "复制本游戏的应答码，发给房主让他放你进去。"},
    {"Everyone in the game. Pick a player to see what you can do.",
     "房间里的所有人。选一名玩家查看可用操作。"},
    {"Players who ask to join your game: let them in or refuse them.",
     "请求加入你房间的玩家：放行或拒绝。"},
    {"Join a friend's game: with a code they sent you, or the last game again.",
     "加入朋友的房间：用他发来的邀请码，或再次加入上一个房间。"},
    {"Back to the rows before. B does the same.",
     "返回上一级。按 B 效果相同。"},
    {"Refuses the first player who asks to join your game.",
     "拒绝第一个请求加入的玩家。"},
    {"Joins with the code you copied. You play on the host's save; yours are not touched.",
     "用你复制的邀请码加入。你在房主的存档上游玩，自己的存档不动。"},
    {"Joins the last game you played in again.",
     "再次加入你上次玩的房间。"},
    {"Your game now: what co-op is doing, the lines to give your friends, and why it stopped.",
     "你当前的房间：联机状态、给朋友的连接信息，以及停止的原因。"},
    {"Copies your address on this network. Friends paste it in Join a game's Room row.",
     "复制同一网络的朋友用来加入你的连接信息。"},
    {"Copies your address on your VPN. Friends paste it in Join a game's Room row.",
     "复制 VPN 里的朋友用来加入你的连接信息。"},
    {"Loads the host's save again, so your game matches theirs.",
     "重新载入房主的存档，让你的游戏和他的一致。"},
    {"This player: go to them, or mute their voice or chat for you.",
     "这名玩家：传送到他身边，或为你自己静音他的语音或聊天。"},
    {"The next page of players.",
     "下一页玩家。"},
    {"The host's controls for this player: mute them for everyone, kick or ban.",
     "房主对这名玩家的操作：为所有人静音、踢出或封禁。"},
    {"Takes you to this player.",
     "传送到这名玩家身边。"},
    {"Mutes this player's voice for you only, or lets you hear it again.",
     "只为你静音这名玩家的语音，或重新听到。"},
    {"Hides this player's chat for you only, or shows it again.",
     "只为你隐藏这名玩家的聊天，或重新显示。"},
    {"Mutes this player's voice for everyone, or unmutes it.",
     "为所有人静音这名玩家的语音，或取消静音。"},
    {"Mutes this player's chat for everyone, or unmutes it.",
     "为所有人屏蔽这名玩家的聊天，或取消屏蔽。"},
    {"Sends this player out of your game. Press A again to confirm.",
     "把这名玩家踢出你的房间。再按一次 A 确认。"},
    {"Keeps this player out until you stop hosting. Press A again to confirm.",
     "在你停止房间之前不让这名玩家进入。再按一次 A 确认。"},
    {"Type the room name your friend gave you, or their address (192.168.1.5:27510).",
     "输入朋友给你的房间名称。"},
    {"Type the game's join password, if it has one.",
     "输入房间的加入密码（如果有）。"},
    {"Joins that room with the password typed.",
     "用输入的密码加入该房间。"},
    {"Games on your network that you can join.",
     "你网络里可以加入的房间。"},
    {"This game: type its join password if it has one, then join.",
     "这个房间：有密码就先输入，然后加入。"},
    {"Joins this game with the password typed.",
     "用输入的密码加入这个房间。"},
    {"The next page of games.",
     "下一页房间。"},
    {"When on, co-op joins the game again by itself if the connection drops.",
     "开启后，连接断开时联机会自动重新加入房间。"},
    {"Shows your game's join password, or hides it again.",
     "显示你房间的加入密码，或重新隐藏。"},
    {"Your game's join password: show it, or change it.",
     "你房间的加入密码：显示或更改。"},
    {"Type a new join password. Players who join from now on need it.",
     "输入新的加入密码。之后加入的玩家需要它。"},
    {"Type the port your game uses when you host. Hosting starts again on it.",
     "输入你开房时使用的端口。房间会在该端口重新开启。"},
    {"Type the relay's address to see its public rooms. It is saved.",
     "输入中继的地址以查看它的公开房间。会被保存。"},
    {"Type words to find rooms with them in their names.",
     "输入文字，查找名称中含有它的房间。"},
    {"Lists the games on your network.",
     "列出你网络里的房间。"},
    {"Lists the public rooms online.",
     "列出在线的公开房间。"},
    {"Looks for games again.",
     "重新查找房间。"},
    {"When on, your game's room is listed online while you host, so anyone can find it.",
     "开启后，你开房时房间会列在网上，任何人都能找到。"},
    {"Switches between the public rooms online and the games on your network.",
     "在线上公开房间和本网络房间之间切换。"},
    {"Which games the list shows: all, open ones, or this version only.",
     "列表显示哪些房间：全部、开放的，或仅此版本。"},
    {"The list's order: most players, fewest players, or by name.",
     "列表的顺序：人数最多、人数最少，或按名称。"},
    {"Type the room name your game has when you host. It is saved.",
     "输入你开房时的房间名称。会被保存。"},
    {"Customize Link, co-op settings, the chat's commands and local co-op.",
     "林克外观、联机设置、聊天命令和本地双人。"},
    {"This page's rows are on the list. Right or A to pick one.",
     "这一页的选项在右边的列表里。按右或 A 选择。"},
    {"Host a game: start it, then give your friends its code and let them in.",
     "创建房间：开房后把邀请码给朋友，再放他们进来。"},
    {"Co-op settings at the host rows: game, approving joins, PvP and Down but not out.",
     "联机设置里的房主选项：游戏、审批加入、PvP 和倒地不死。"},
    {"A game you can join: A opens it, with a row for its join password if it has one.",
     "可以加入的房间：按 A 打开，有密码的会有一行输入密码。"},
    {"Left and Right pick a letter, A types it. Delete, OK and Cancel are below. A keyboard types too.",
     "左右选字母，A 输入。下方有删除、确定和取消。键盘也能输入。"},
    // (the port's state on the details list, the "(you)" after the own name,
    // the turned-away line's endings: pieces of lines the module composes)
    {"open", "开放"},
    {"shut", "未开放"},
    {" Leave.", " 请先离开。"},
    {" Leave, then join again.", " 请先离开，稍后再加入。"},
    {"{}  < {} of {} >", "{}  < {}/{} >"},

};

// ---------------------------------------------------------------------------
// Traditional Chinese.

constexpr Entry kzh_Hant[] = {
    {"Multiplayer", "連線"},
    {"Host a game", "建立房間"},
    {"Join a game", "加入房間"},
    {"Local co-op", "本機雙人"},
    {"Settings", "設定"},
    {"Commands", "指令"},

    {"Hosting", "房間已開"},
    {"Starting...", "啟動中…"},
    {"Joined", "已加入"},
    {"Joining...", "加入中…"},
    {"Copy", "複製"},
    {"Paste", "貼上"},
    {"Same network or VPN", "同一網路或 VPN"},
    {"Stop hosting", "停止房間"},
    {"Start hosting", "建立房間"},
    {"Stop", "停止"},
    {"Start", "開始"},
    {"Press again to confirm", "再按一次確認"},
    {"Players", "人數"},
    {"Copy your answer code", "複製你的邀請碼"},
    {"Leave the game", "離開房間"},
    {"Leave", "離開"},
    {"Join", "加入"},
    {"Clear", "清除"},
    {"Open the chat", "開啟聊天"},
    {"Your name", "你的名字"},
    {"Link's look", "林克外觀"},
    {"By player number", "依玩家編號"},
    {"Players when you host", "開房人數"},
    {"Proximity voice chat", "鄰近語音"},
    {"Off", "關閉"},
    {"On", "開啟"},

    {"Open", "打開"},
    {"Type", "輸入"},
    {"Choose", "執行"},
    {"Change", "更改"},
    {"Back", "返回"},
    {"Close", "關閉"},
    {"Done", "完成"},
    {"Cancel", "取消"},

    {"Starts a game on this PC and makes a code. Send the code to your friends; they choose Join a "
     "game and paste it. They play on your save.",
     "在本機開房並產生邀請碼。傳給朋友，他們選「加入房間」貼上即可，在你的存檔上玩。"},
    {"Joins a friend's game with the code they sent you. You play on their save; your own saves "
     "are not touched.",
     "用朋友傳來的邀請碼加入。你在他存檔上玩，自己的存檔不動。"},
    {"You are in a friend's game. To host your own, leave it first: Join a game, then Leave the game.",
     "你在朋友的房間裡。想自己開房，先離開：加入房間 → 離開房間。"},
    {"Your game: the code for your friends, who joined, and Stop hosting.",
     "你的房間：邀請碼、已加入的人、停止房間。"},
    {"You are hosting. To join a friend's game, stop yours first: Host a game, then Stop hosting.",
     "你正在開房。想加入朋友的房間，先停止自己的：建立房間 → 停止房間。"},
    {"The game you joined, and Leave the game.", "你加入的房間，以及離開房間。"},
    {"Two players on this PC.", "同一台電腦兩人遊玩。"},
    {"Your name, Link's look, how many players can join your game, voice chat, the chat key, which controller this game reads, and players on the map.",
     "名字、林克外觀、房間人數上限、語音聊天、聊天鍵、本遊戲讀取哪個手把，以及地圖上的玩家。"},
    {"The chat's commands, and the key that opens the chat.", "聊天指令，以及開啟聊天的按鍵。"},
    {"Only when a friend's game shows an answer code (their way in was blocked): copy the code they "
     "send you, then press this.",
     "僅當朋友的遊戲顯示「邀請碼」（他被路由器擋住）時：複製他傳來的碼，再按這裡。"},
    {"For friends in the same house, on your home network: copies one line with this PC's address. They paste it in Join a game instead of the code.",
     "給同屋、同一家用網路的朋友：複製含本機位址的一行，他在「加入房間」貼上這一行而不是邀請碼。"},
    {"Ends your game for everyone in it.", "結束房間，所有人都退出。"},
    {"Starts a game on this PC and makes a code for your friends.", "在本機開房並產生邀請碼。"},
    {"The most players in your game, you included.", "房間人數上限（含你自己）。"},
    {"Your friend's router blocks the way in: send them this answer code (it is copied "
     "already); they paste it on their Host page.",
     "朋友的路由器擋住了入口：把這個邀請碼傳給他（已複製），他在「建立房間」頁貼上。"},
    {"Leaves your friend's game. Their game goes on without you.", "離開朋友的房間，他的房間繼續。"},
    {"Joins the last game you were in, with the same code. It works while your friend is still "
     "hosting that game.",
     "用同一邀請碼回到上次的房間（朋友仍在開房時有效）。"},
    {"Joins your friend's game.", "加入朋友的房間。"},
    {"Split screen (experimental): two full games on this PC.", "分割畫面（實驗性）：在這台電腦上執行兩個完整遊戲。"},
    {"1. Two kits (or Nucleus Co-op), each started once.", "1. 兩個套件（或 Nucleus Co-op），各啟動一次。"},
    {"2. Each game its own controller: Settings > Controller.", "2. 每個遊戲用自己的手把：設定 > 手把。"},
    {"3. Host in one game, Join in the other (Same network row).", "3. 一個遊戲裡建立房間，另一個裡加入（同一網路那一列）。"},
    {"Steps: PLAY-LAN.md. Native split screen comes later.", "步驟：PLAY-LAN.md。原生分割畫面以後提供。"},
    {"The chat key is off. To chat, choose a key in Settings, Chat key.", "聊天鍵已關閉。要聊天，請在「設定 → 聊天鍵」裡選一個鍵。"},

    {"Lists the other players, with their numbers.", "列出其他玩家及編號。"},
    {"Takes you to that player: the whole name, the start of it, or the player's number (/teleport 2). In another "
     "place, talk to someone or read a sign within a minute to travel. Not during a cutscene, a talk or a boss "
     "fight.",
     "傳送到該玩家：全名、名字開頭或編號（/teleport 2）。跨區域時，先在一分鐘內和某人對話或讀告示牌。過場、對話、Boss 戰中不可用。"},
    {"The same as /teleport.", "同 /teleport。"},
    {"Says whether players can hurt each other (PvP) in this game.", "查看本房間是否允許玩家互相傷害（PvP）。"},
    {"The host only: lets players hurt each other, or stops it, for everyone.",
     "僅房主：為所有人開啟或關閉玩家互相傷害。"},

    {"The name the other players see: 1 to 16 characters, typed with the keyboard.",
     "其他玩家看到的名字：1 到 16 個字元，用鍵盤輸入。"},
    {"The colour of your Link's tunic and cap, as you and the other players see it. By player "
     "number: each player's own colour.",
     "你的林克衣服和帽子的顏色（你和別人看到的）。依玩家編號：每人一個顏色。"},
    {"The most players in a game you host, you included.", "你開房時的人數上限（含你自己）。"},
    {"Talk with players near your Link through your microphone; they sound quieter the farther away "
     "they are. Off: you neither send nor hear voices.",
     "用麥克風和靠近你的玩家說話；距離越遠聲音越小。關閉：不收也不發。"},

    {"Your name: 1 to 16 characters. It was not changed.", "名字需 1 到 16 個字元，未修改。"},
    {"Co-op is on", "連線已開啟"},
    {"Starting your game...", "正在建立房間…"},
    {"Hosting: waiting for friends", "房間已開：等待朋友加入"},
    {"In a friend's game", "已在朋友房間"},
    {"Co-op started with the game (Host.bat, Join.bat or coop.ini). To host or join another game, quit and start the "
     "game again.",
     "本局連線是隨遊戲啟動的（Host.bat、Join.bat 或 coop.ini）。要另開或加入其他房間，請退出遊戲重開。"},
    {"Not now.", "現在不行。"},
    {"Co-op started with the game: Host.bat, Join.bat or coop.ini.", "連線隨遊戲啟動：Host.bat、Join.bat 或 coop.ini。"},
    {"Who is in the game: the Lobby tab.", "房間裡有誰：看大廳頁。"},
    {"To host or join another game, start the game again.", "要另開或加入其他房間，請重開遊戲。"},

    {"Co-op is on already in this game: stop it first, or start the game again.",
     "本局連線已經在跑了：先停止，或者重開遊戲。"},
    {"Co-op stopped. You play on alone.", "連線已停止，你獨自遊玩。"},
    {"The server is not running yet.", "伺服器還沒起來。"},
    {"Your clipboard is empty: copy your friend's answer code first, then press this again.",
     "剪貼簿是空的：請先複製朋友傳來的邀請碼，再按一次這裡。"},
    {"That answer code could not be used: host again and ask your friend to join again.", "這個邀請碼用不了：請重新開房，並讓朋友重新加入。"},
    {"The clipboard could not be used: write the code down instead.", "剪貼簿用不了：請把碼記下來。"},
    {"answer code taken: connecting to your friend", "已接受邀請碼：正在連線朋友"},
    {"Connected!", "已連線！"},
    {"A settings file could not be written.", "有一個設定檔寫不進去。"},
    {"No co-op kit found with this game: only your name was saved (coop.ini).",
     "這個遊戲旁邊沒找到連線套件：只儲存了你的名字（coop.ini）。"},
    {"Saved. Co-op is on: some settings count the next time you host or join.",
     "已儲存。本局連線在跑：部分設定下次開房/加入時才生效。"},
    {"Link wears it when this menu closes.", "關閉此選單後林克就會換上。"},

    {"No {} yet.", "還沒有{}。"},
    {"Copied: {}", "已複製：{}"},
    {"Join {} again", "再次加入 {}"},
    {"Hosting: {} players", "房間中：{} 人"},
    {"Co-op is on: {} players", "連線已開啟：{} 人"},
    {"{} friend(s) joined.", "{} 位朋友已加入。"},
    {"Friends on your {} paste this line in Join (address and password):",
     "同屬{}的朋友把這一行貼到「加入房間」（位址+密碼）："},
    {"Friends on your {} paste this line in Join (no password needed):",
     "同屬{}的朋友把這一行貼到「加入房間」（不需要密碼）："},
    {"Getting {}'s save...", "正在取得 {} 的存檔…"},
    {"Loading {}'s save...", "正在載入 {} 的存檔…"},
    {"{}'s save is not here yet (it still loads by itself if it comes): Continue plays your own save, New Game starts a new one.",
     "{} 的存檔還沒到（到了仍會自動載入）：繼續遊戲用自己的存檔，新遊戲開一個新的。"},
    {"{} has no save yet: New Game starts one, Continue plays your own.",
     "{} 還沒有存檔：新遊戲開一個，繼續遊戲用自己的。"},
    {"Press Continue to play {}'s save.", "按「繼續遊戲」玩 {} 的存檔。"},
    {"Press {} in the game to open the chat box; Enter sends, Esc closes. A line that starts with / is a command, not chat. To use another key: Settings, Chat key.",
     "遊戲中按 {} 打開聊天框；Enter 傳送，Esc 關閉；以 / 開頭的行是指令。改鍵：「設定 → 聊天鍵」。"},
    {"invite code", "邀請碼"},
    {"answer code", "邀請碼"},
    {"Multiplayer: {}", "連線：{}"},

    {"That answer code didn't work: ask your friend to copy it again.",
     "這個邀請碼無效：請朋友再複製一次。"},
    {"Your code for friends is still:", "給朋友的邀請碼仍是："},
    {"That code is not right.", "這個碼不對。"},
    {"Ask your friend to copy their code again and send it to you.",
     "請朋友再複製一次他的碼傳給你。"},
    {"Another co-op window is already open on this PC.", "這台電腦上已經開著一個連線視窗。"},
    {"Close it (or restart the PC), then press Host again.",
     "關掉它（或重開電腦），再按一次「建立房間」。"},
    {"Close it (or restart the PC), then press Join again.",
     "關掉它（或重開電腦），再按一次「加入房間」。"},
    {"Co-op could not start.", "連線沒能啟動。"},
    {"Check that this PC is online, then try again. If it keeps failing, restart the game.",
     "先確認這台電腦連網，再試一次。一直失敗就重開遊戲。"},
    {"Your name is too long.", "你的名字太長。"},
    {"Pick a shorter one in Multiplayer, Settings.", "在「連線 → 設定」裡換一個短一點的。"},
    {"It is copied: paste it into your chat with them (Ctrl+V).",
     "已複製：貼到和朋友的聊天裡（Ctrl+V）。"},
    {"No code could be made: your internet connection blocks it.",
     "產生不了邀請碼：你的網路擋住了。"},
    {"Friends on the same home network or VPN can still join.",
     "同屋或同一 VPN 的朋友仍然能加入。"},
    {"Your router may block friends: if they cannot join, turn on UPnP in the router's settings.",
     "路由器可能擋住朋友：如果他們進不來，在路由器設定裡打開 UPnP。"},
    {"Hosting did not start.", "房間沒有開起來。"},
    {"Check that this PC is online, then press Host again.",
     "先確認這台電腦連網，再按一次「建立房間」。"},
    {"Your friend's router blocks the way in.", "朋友的路由器擋住了入口。"},
    {"Send your friend this answer code; they press \"Paste answer code\" on their Host page:",
     "把這個邀請碼傳給朋友，讓他在「建立房間」頁按「貼上朋友的邀請碼」："},
    // Row 209: still no way in after the helper's wait
    {"If they pasted it and nothing happens, both routers are strict or a provider shares one address (CGNAT): both join a free VPN network (Radmin VPN or Tailscale); the host copies the line from \"VPN\" on their Host page and you paste it in Join a game.",
     "貼上後沒反應：路由器嚴格或 CGNAT。兩人裝 Radmin VPN 或 Tailscale，房主複製「VPN」行給你。"},
    {"Or ask them to turn on UPnP in their router's settings and host again.",
     "或者請他打開路由器的 UPnP 再開一次房。"},
    {"Connected! Choose your file and play.", "已連線！選擇存檔開始玩。"},
    {"Your friend could not be reached.", "聯絡不上你的朋友。"},
    {"Check that they are hosting right now and that the code is their newest one.",
     "確認他此刻正在開房，而且這個碼是他最新的。"},
    {"Same home network or VPN as them? Ask for the line from \"Same network\" or \"VPN\" on their Host page.",
     "和他同屋或同一 VPN？請他給你「同一網路」或「VPN」那一行。"},

    {"No home-network or VPN address was found on this PC.",
     "這台電腦上沒找到內網或 VPN 位址。"},
    {"On a VPN? Start your VPN program (Radmin VPN, Hamachi), then press this again.",
     "在用 VPN？先啟動 VPN 程式（Radmin VPN、Hamachi），再按一次這裡。"},
    {"Type it into your chat with them, exactly as it is.",
     "原樣打進和朋友的聊天裡。"},
    {"If that does not work, try another of this PC's addresses in its place:", "如果不行，換用本機的另一個位址："},
    {"If Windows asks about the firewall, allow the game on private networks.",
     "如果 Windows 問防火牆，允許遊戲在專用網路上通行。"},
    {"home network", "內網"},

    {"Paste or type the invite code your host sent you first.",
     "請先貼上或輸入房主傳來的邀請碼。"},
    {"That invite code is not right; ask the host to copy it again.",
     "這個邀請碼不對：請房主再複製一次。"},
    {"The join password after the address: no spaces, at most 128 characters.",
     "位址後面的加入密碼：不能有空格，最多 128 個字元。"},
    {"That is not an invite code or a server address.", "這不是邀請碼，也不是伺服器位址。"},
    {"hosting", "開房中"},
    {"joining", "加入中"},
    {"joined", "已加入"},

    {"Say something (Enter sends, Esc closes)", "說點什麼（Enter 傳送，Esc 關閉）"},
    {"Player", "玩家"},
    {"State", "狀態"},
    {"Ping", "延遲"},
    {"Place", "地點"},
    {"Scene", "場景"},
    {" (you)", "（你）"},
    {"?", "?"},

    {"Co-op item cheats (debug): a click or Enter gives, F8 or Esc closes",
     "連線物品作弊（除錯）：點擊或 Enter 給予，F8 或 Esc 關閉"},
    {"Find: ", "尋找："},
    {"Quick gifts (type to find any item flag):", "快捷禮物（輸入可尋找任意物品標記）："},
    {"Item flags with that in the name:", "名字裡含該字串的物品標記："},
    {"(none)", "（無）"},
    {"Gold Skulltula token (+1)", "金骷髏徽章（+1）"},
    {"Heart piece (+1, count only, no heart shown)", "心之碎片（+1，只計數，不顯示心）"},
    {"Heart container (+1 heart)", "心之容器（+1 顆心）"},
    {"Small key, Forest Temple (+1)", "小鑰匙，森之神殿（+1）"},
    {"Hookshot", "鉤索"},
    {"Song of Storms", "暴風之歌"},

    // ---- 0.11: the rows and lines added since (pr224 merge) -------------
    {"Same network", "同一網路"},
    {"Paste answer code (or Ctrl+V)", "貼上朋友的邀請碼（或 Ctrl+V）"},
    {"For friends on a VPN with you (Radmin VPN, Hamachi, ZeroTier, Tailscale, WireGuard): copies one line with this PC's VPN address. They paste it in Join a game instead of the code.",
     "給同一 VPN 的朋友：複製含你 VPN 位址的一行，他在「加入房間」貼上它（不是邀請碼）。"},
    {"Customize Link", "自訂林克"},
    {"A colour for each part of your tunics, shields, swords, boots and gauntlets, with a picture. Your Link wears it when you close the menu.",
     "為束衣、盾、劍、靴子和護手的每個部位選顏色，附效果圖。關閉選單時林克換上。"},
    {"Chat key", "聊天鍵"},
    {"The key that opens the chat box in the game. Off: no chat box.", "遊戲中打開聊天框的鍵。關閉：沒有聊天框。"},
    {"Controller", "手把"},
    {"Which controller this game reads: all of them (only while its window is in front), one of them (also behind another window: two games on one PC, each with its own), or none.",
     "本遊戲讀取哪個手把：全部（視窗在前景時）、其中一個（背景也讀），或不讀。"},
    {"Keyboard and mouse", "鍵盤和滑鼠"},
    {"Window in front: the keyboard and mouse count while this game's window is in front. Also in background: the keys count behind other windows too. Off: neither (a controller only).",
     "視窗在前景：僅本遊戲在前景時鍵鼠有效。背景也有效：其他視窗後面按鍵也算。關閉：都不用。"},
    {"Show players on map", "在地圖上顯示玩家"},
    {"The other players as arrows in their colours on the minimap and on the Map page's area and dungeon maps (not the world map). Off: neither shows them.",
     "其他玩家以自己顏色的箭頭顯示在小地圖和地圖頁上（世界地圖不顯示）。關閉：不顯示。"},
    {"Names on map", "地圖上的名字"},
    {"Each player's name beside their arrow on the maps. Off: the arrows only.", "地圖上每個箭頭旁顯示玩家名字。關閉：只顯示箭頭。"},
    {"Split screen (experimental) runs two full games on this PC, one per player: about 10 GB of RAM each and a strong graphics card. Start two kits (or use Nucleus Co-op), give each game its own controller in Settings, Controller (controller 1, controller 2 or the keyboard), then Host a game in one and Join a game in the other with the Same network line. The steps are in PLAY-LAN.md. Native split screen, one game for both, comes in a later release.",
     "分割畫面（實驗性）：本機一人一個遊戲（各約 10 GB 記憶體）；兩個套件一建一加，見 PLAY-LAN.md。"},
    {"No home-network address was found on this PC.", "這台電腦上沒找到家用網路位址。"},
    {"Friends somewhere else join with your invite code; on a VPN with you, they use the VPN row.",
     "不在同屋的朋友用邀請碼加入；和你同一 VPN 的朋友用「VPN」那一行。"},
    {"No VPN found.", "沒找到 VPN。"},
    {"Using one (Radmin VPN, Hamachi, ZeroTier, Tailscale, WireGuard)? Start it, then press this again.",
     "在用 VPN（Radmin VPN、Hamachi、ZeroTier、Tailscale、WireGuard）？先啟動它，再按一次這裡。"},
    {"Host a game first: a friend's answer code is pasted while you host.", "請先開房：朋友的邀請碼要在開房時貼上。"},
    {"There is no invite code this time, so no answer code: friends on the same network or a VPN use the Same network or the VPN row.",
     "這次沒有邀請碼：同屋或同 VPN 的朋友請用「同一網路」或「VPN」那一行。"},
    {"No co-op kit found with this game: the choice counts until the game closes.", "這個遊戲旁邊沒找到連線套件：這個選擇到遊戲關閉前有效。"},
    {"A settings file could not be written: the choice counts until the game closes.", "有一個設定檔寫不進去：這個選擇到遊戲關閉前有效。"},
    {"The clipboard could not be read (another program had it open): press this again.", "剪貼簿讀不了（被別的程式占用）：再按一次這裡。"},
    {"That is your own invite code: copy the answer code your friend sends back to you.", "這是你自己的邀請碼：要複製的是朋友回傳給你的那個。"},
    {"Getting {}'s save: it loads by itself when it is here...", "正在取得 {} 的存檔：到了會自動載入…"},
    {"{}'s game ended before the save came: Continue plays your own save, New Game starts a new one.",
     "{} 的遊戲在存檔送到前結束了：繼續遊戲用自己的存檔，新遊戲開一個新的。"},
    {"Host save loading, don't load a save.", "房主存檔載入中，先別載入存檔。"},
    {"Success, load any save.", "成功，載入任意存檔。"},
    {"Success, load any save for changes to occur.", "成功，載入任意存檔以生效。"},
    {"You joined with a file loaded: the host's save is coming. To play from the host's progress, go back to the "
     "title and load a save once the chat says Success.",
     "你在已載入存檔時加入：房主的存檔正在傳來。要從房主的進度遊玩，請回到標題畫面，等聊天欄顯示「成功」後再載入存檔。"},
    {"That save loaded before the host's save was in: go back to the title and load a save after Success.",
     "這個存檔在房主存檔送到前就載入了：回到標題畫面，等「成功」後再載入存檔。"},
    {"The host's save did not come: play on, or join again to get it.", "房主的存檔沒有送到：繼續玩，或重新加入來取得。"},
    {"The host has no save yet: New Game starts one, Continue plays your own.", "房主還沒有存檔：新遊戲開一個，繼續遊戲用自己的。"},
    {"Getting {}'s save: don't load a save yet...", "正在取得 {} 的存檔：先別載入存檔…"},
    {"{}'s save is in: load any save.", "{} 的存檔已到：載入任意存檔。"},
    {"{}'s save is not here yet (the chat says Success when it is): Continue plays your own save, New Game starts a new one.",
     "{} 的存檔還沒到（到了聊天會顯示「成功」）：繼續遊戲用自己的存檔，新遊戲開一個新的。"},

    // ---- The Lobby and Mods tabs (0.11) --------------------------------
    {"Lobby", "大廳"},
    {"Mods", "模組"},
    {"You are not in a game.", "你不在任何遊戲裡。"},
    {"Host one or join a friend's on the Multiplayer tab; the players show here.", "在「連線」頁建立房間或加入朋友的房間，玩家會顯示在這裡。"},
    {"The players show here once this game is in the session.", "這局進了遊戲後，玩家會顯示在這裡。"},
    {"Load your file to play: the others see you once you do.", "載入存檔才能玩：載入之後其他玩家才看得到你。"},
    {"Puts the invite code on the clipboard. Share it in DMs only (it contains your internet address); your friend pastes it in Join a game.",
     "把邀請碼複製到剪貼簿。只私訊發給朋友（裡面有你的公網位址）；他把它貼上到「加入房間」裡。"},
    {"Co-op is starting...", "連線正在啟動…"},
    // Row 208: the Lobby tab while this game is not in the session yet
    {"The host has to let you in.", "房主需要讓你進入。"},
    {"They answer with /allow in their chat. This page joins by itself once they do.", "房主在聊天裡輸入 /allow 回應。回應後這裡會自動加入。"},
    {"The host's game has not answered yet.", "房主的遊戲還沒有回應。"},
    {"Ask the host to choose Host (Multiplayer tab, or the title screen). Keep this page open: it joins by itself.", "請房主選擇「建立房間」（「連線」頁或標題畫面）。保持此頁開啟：會自動加入。"},
    {"Ask the host to choose Host (Multiplayer tab, or the title screen). If they host already, send them this answer code: {}", "請房主選「建立房間」（連線頁或標題）。已建的話，把這個回應碼發給他：{}"},
    {"Joining the host's game...", "正在加入房主的遊戲…"},
    {"Looking for the host's game...", "正在尋找房主的遊戲…"},
    {"Open place", "空位"},
    {"Invite", "邀請"},
    {"Copy the invite code", "複製邀請碼"},
    
    {"The invite code is not ready yet (see the Multiplayer tab).", "邀請碼還沒準備好（見「連線」頁）。"},
    {"Only the host has the invite code: ask them for it.", "只有房主有邀請碼：向他要。"},
    {"Host's game", "房主的遊戲"},
    {"Not known yet", "還不知道"},
    {"Host", "房主"},
    {"Mute their voice (only you)", "屏蔽他的語音（只對你）"},
    {"You stop hearing them. Only in your game: nobody is told.", "你不再聽到他說話。只在你這邊生效，不會通知任何人。"},
    {"Mute their chat (only you)", "屏蔽他的聊天（只對你）"},
    {"Their chat lines stop showing in your game. Nobody is told.", "他的聊天不再顯示在你的遊戲裡。不會通知任何人。"},
    {"Teleport to them", "傳送到他身邊"},
    {"Your Link goes to where they stand, as /teleport does (they must not be busy or in a boss fight).",
     "你的林克傳送到他站的位置，效果同 /teleport（他不能正在忙碌或打 BOSS）。"},
    {"This is you. Pick another player to mute them or go to them.", "這是你自己。選擇其他玩家可以屏蔽他或傳送到他那裡。"},
    {"Mute their voice for everyone", "對所有人屏蔽他的語音"},
    {"The server stops passing their voice on to anyone.", "伺服器不再把他的語音轉發給任何人。"},
    {"Mute their chat for everyone", "對所有人屏蔽他的聊天"},
    {"The server drops their chat lines.", "伺服器會丟棄他的聊天訊息。"},
    {"Kick", "踢出"},
    {"Takes them out of the game. They can join again.", "把他踢出遊戲，他還能再加入。"},
    {"Ban for this session", "本局封禁"},
    {"Takes them out; they cannot join again, under any name, until you stop hosting.", "把他踢出；在你停止開房之前，他換任何名字都進不來。"},
    {"Press again to kick", "再按一次踢出"},
    {"Press again to ban", "再按一次封禁"},
    {"The invite code is on the clipboard.", "邀請碼已放進剪貼簿。"},
    {"Resync from host", "從房主重新同步"},
    {"Gets the host's save again. Back on the title, it is switched to once the chat says Success; while you play nothing changes until then. Your own saves are never touched.", "重新取房主的存檔：回標題，聊天顯示 Success 後載入即可；你的檔不變。"},
    {"Asked the host for its save: the chat says how it goes.", "已向房主要存檔：進展見聊天。"},
    {"The players of your game show here once you host or join.", "開房或加入後，你遊戲裡的玩家會顯示在這裡。"},
    {"downed", "倒地"},
    {"out", "出局"},
    {"fainted", "力盡"},
    {"talking", "說話中"},
    {"muted", "已靜音"},
    {"voice", "語音"},
    {"chat", "聊天"},
    {"voice and chat", "語音和聊天"},
    {"Off / On", "關 / 開"},
    {"red", "紅色"},
    {"orange", "橙色"},
    {"yellow", "黃色"},
    {"green", "綠色"},
    {"cyan", "青色"},
    {"blue", "藍色"},
    {"purple", "紫色"},
    {"pink", "粉色"},
    {"white", "白色"},
    {"black", "黑色"},
    {"brown", "棕色"},
    {"gray", "灰色"},
    {"grey", "灰色"},
    {"This mod is gone from the folder.", "這個模組已從資料夾裡消失。"},
    {"Randomizer", "隨機模式"},
    {"Off: the game leaves this mod out from its next start.", "關閉：遊戲下次啟動時不會載入這個模組。"},
    {"(empty)", "（空）"},
    {"In this co-op game the host sets this.", "連線時由房主設定。"},
    {"Counts after a restart.", "重新啟動後生效。"},
    {"Type or Ctrl+V, then Enter. Esc: as it was.", "輸入或按 Ctrl+V，然後按 Enter。Esc：保持原樣。"},
    {"{} characters ({} of {} bytes)", "{} 個字符（{} / {} 字節）"},
    {"Reset the game to use the changes.", "重新啟動遊戲以套用變更。"},
    {"Switch", "切換"},
    {"Co-op: waiting for the host's list of mods.", "連線：正在等待房主的模組清單。"},
    {"Co-op: your mods match the host's.", "連線：你的模組與房主一致。"},
    {"Host: {}", "房主：{}"},
    {"Host: {} (you)", "房主：{}（你）"},
    {"{} (you)", "{}（你）"},
    {"Players  {}", "玩家  {}"},
    {"Player {}", "玩家 {}"},
    {", the host", "，房主"},
    {"{} hearts", "{} 顆心"},
    {"{} ms", "{} 毫秒"},
    {"{} / {} hearts", "{} / {} 顆心"},
    {"{} more player can join", "還能進 {} 人"},
    {"{} more players can join", "還能進 {} 人"},
    {"The host muted their {} for everyone.", "房主對所有人屏蔽了他的{}。"},
    {"Teleporting to {}: the chat says how it goes.", "正在傳送到 {}：過程會顯示在聊天裡。"},
    {"Kicking {}.", "正在踢出 {}。"},
    {"Banning {}.", "正在封禁 {}。"},
    {"Restart needed: {}", "需要重新啟動：{}"},
    {"No mods in {}. Put each mod in its own folder there.", "{} 裡沒有模組。每個模組放一個自己的資料夾。"},
    {"Randomizer: {}", "隨機模式：{}"},
    {"Co-op: {}", "連線：{}"},
    {"Player {} (you)", "玩家 {}（你）"},
    {"Player {}. Press to see what you can do.", "玩家 {}。按這裡查看能做什麼。"},
    {"Player {}. Press to see yourself.", "玩家 {}。按這裡查看自己的情況。"},
    {"Voice mode", "語音模式"},
    {"Open mic: you are heard whenever you speak (silence and quiet noise are not sent). Push to talk: only while you hold {}. On speakers, not headphones? Push to talk keeps the others' voices from coming back to them through your microphone.",
     "自由麥：說話即被聽到（靜音和輕聲不發送）。按鍵說話：按住 {} 才發送；用喇叭時建議開。"},
    {"Starts a game on this PC and makes a code. Send the code to your friends; they choose Join a game and paste it. They play on your save.",
     "在本機開房並產生邀請碼。把碼發給朋友，他們選「加入房間」貼上。他們玩的是你的存檔。"},
    {"Joins a friend's game with the code they sent you. You play on their save; your own saves are not touched.",
     "用朋友傳來的邀請碼加入他的房間。你玩他的存檔，自己的存檔不受影響。"},
    {"Only when a friend's game shows an answer code (their way in was blocked): copy the code they send you, then press this.",
     "僅當朋友的遊戲顯示「邀請碼」（他被路由器擋住）時：複製他傳來的碼，再按這裡。"},
    {"Your friend's router blocks the way in: send them this answer code (it is copied already); they paste it on their Host page.",
     "朋友的遊戲被路由器擋住了：把這個邀請碼發給他（已複製），他貼到自己的「建立房間」頁。"},
    {"Joins the last game you were in, with the same code. It works while your friend is still hosting that game.",
     "用同一邀請碼回到上次的房間（朋友仍在開房時有效）。"},
    {"The colour of your Link's tunic and cap, as you and the other players see it. By player number: each player's own colour.",
     "你的林克束衣和帽子的顏色，你自己和其他玩家看到的樣子。按玩家編號：每人用自己的顏色。"},
    {"Talk with players near your Link through your microphone; they sound quieter the farther away they are. Off: you neither send nor hear voices.",
     "用麥克風與林克附近的玩家說話；離得越遠聲音越小。關閉：不傳送也不接收語音。"},
    {"Push to talk", "按鍵說話"},
    // (the start screen's ask for a /bugreport after a crash, coop_problem_ask.h kWords: 40 bytes each at most)
    {"The game crashed last time.", "遊戲上次當機了。"},
    {"Loading got stuck last time.", "上次載入卡住了。"},
    {"Please send /bugreport on Discord", "請在 Discord 傳送 /bugreport"},
    {"with the zip of collect-logs.cmd.", "附上 collect-logs.cmd 的壓縮檔。"},
    {"OK", "確定"},
    // (a character not downloaded, Snail's Character Select: coop_char_slots.h MissingLine)
    {"This character is not downloaded: press N at the kit's start to get Snail's NPC characters.", "這個角色還沒下載：在套件啟動時按 N，即可取得 Snail 的 NPC 角色。"},
    {"A player", "一名玩家"},
    {"{} plays a character you have not downloaded, shown as Link (press N at the kit's start to get Snail's NPC characters).", "{} 用的角色你還沒下載，顯示為林克（在套件啟動時按 N，即可取得 Snail 的 NPC 角色）。"},
    {"Player {} plays a character you have not downloaded, shown as Link (press N at the kit's start to get Snail's NPC characters).", "玩家 {} 用的角色你還沒下載，顯示為林克（在套件啟動時按 N，即可取得 Snail 的 NPC 角色）。"},
    {"Open mic", "自由麥"},
    {"The host only: takes that player out of the game. They can join again.", "僅房主：把該玩家踢出遊戲。他還能再加入。"},
    {"The host only: takes that player out, and they cannot join again, under any name, until the host stops hosting.",
     "僅房主：把他踢出；在房主停止開房之前，他換任何名字都進不來。"},
    {"The host: nobody hears that player's voice or sees their chat (the server stops passing them on); add voice or chat for only that (/mute 2 voice). Anyone else: you stop hearing and seeing them yourself, and nobody is told.",
     "房主：所有人不再聽到看到他（加 voice 或 chat 只限其一）；其他人：只有你自己。"},
    {"Undoes /mute (add voice or chat for only that).", "撤銷 /mute（只對語音或聊天就加 voice 或 chat）。"},
    {"Takes you to that player: the whole name, the start of it, or the player's number (/teleport 2). In another place, talk to someone or read a sign within a minute to travel. Not during a cutscene, a talk or a boss fight.",
     "傳送到該玩家：全名、開頭或編號（/teleport 2）。過場動畫、對話或 BOSS 戰中不行。"},
    
    
    {"VPN", "VPN"},
    {"Your friend's router blocks the way in: send them this answer code (it is copied already); they paste it on their Host page.",
     "朋友的遊戲被路由器擋住了：把這個邀請碼發給他（已複製），他貼到自己的「建立房間」頁。"},
    
    {"You", "你"},
    {"You are down", "你倒下了"},
    {"is reviving you", "正在救你"},
    {"Reviving", "正在救"},
    {"Hold B to revive", "按住 B 施救"},
    {"Watching", "正在觀看"},
    {"A: next player", "A：下一位玩家"},
    {"(out of sight)", "（不在視野內）"},
    {"all", "全部"},
    {"none (keyboard + mouse)", "不讀（鍵盤和滑鼠）"},
    {" (not connected)", "（未連接）"},
    {"window in front", "視窗在前景"},
    {"also in background", "背景也有效"},
    {"off", "關閉"},
    {"Tunic", "束衣"},
    {"Kokiri Tunic", "科奇里束衣"},
    {"Goron Tunic", "哥隆束衣"},
    {"Zora Tunic", "佐拉束衣"},
    {"Hylian Shield", "海利亞盾"},
    {"Mirror Shield", "鏡盾"},
    {"Deku Shield", "德庫盾"},
    {"Kokiri Sword", "科奇里劍"},
    {"Master Sword", "大師之劍"},
    {"Biggoron's Sword", "大古隆之劍"},
    {"Boots", "靴子"},
    {"Gauntlets", "護手"},
    {"Frame", "外框"},
    {"Face", "面"},
    {"Emblem", "紋章"},
    {"Rim", "邊"},
    {"Mirror", "鏡面"},
    {"Wood", "木"},
    {"Blade", "劍身"},
    {"Hilt", "劍柄"},
    {"Leather", "皮革"},
    {"Metal", "金屬"},
    {"The tunic and the cap (one piece on adult Link).", "束衣和帽子（成年林克是連體的）。"},
    {"The red cloth; the gold trim and the plates stay.", "紅色布料；金色滾邊和甲片不變。"},
    {"The blue cloth and the scale pattern.", "藍色布料和鱗片花紋。"},
    {"The metal rim, and the cross on the back.", "金屬外框，以及背面的十字。"},
    {"The blue face.", "藍色的盾面。"},
    {"The red bird; the gold Triforce stays.", "紅色鳥紋；金色三角不變。"},
    {"The red rim.", "紅色邊。"},
    {"The mirror.", "鏡面。"},
    {"The whole shield: it is one piece of wood.", "整個盾：它是一整塊木頭。"},
    {"The blade only: the grip is the Hilt below.", "僅劍身：握柄是下面的劍柄。"},
    {"The blade only: the grip and wings are the Hilt below; the gold stays.", "僅劍身：握柄和翼是下面的劍柄；金色部分不變。"},
    {"The leather grip.", "皮革握柄。"},
    {"The blue grip and wings; the gold and the gem stay.", "藍色握柄和翼；金色部分與寶石不變。"},
    {"The blue grip.", "藍色握柄。"},
    {"The leather of every pair: the Kokiri, Hover and Iron Boots (young Link's belts too).",
     "每一雙的皮革：科奇里靴、浮空靴和鐵靴（幼年林克的腰帶也是）。"},
    {"The metal of the Silver and the Golden Gauntlets.", "銀色護手和金色護手的金屬部分。"},
    {"Cap trim", "帽子飾邊"},
    {"The cap's own trims: young Link's headband and knot, adult Link's hood trims (the cap's cloth is the tunic's). The other players see it on you too.",
     "帽子自己的飾邊：幼年林克的頭帶和結，成年林克的兜帽飾邊；其他玩家也看得到。"},
    {"Same as tunic", "同束衣"},
    {"All parts to the game's own", "全部恢復遊戲自帶"},
    {"A Character Select character is picked: it keeps its own colours (X on its Characters page); these colours show on Link when you pick Link again.", "已選 Character Select 角色：它保留自己的配色（在其頁面按 X）。"},
    {"Every part in the game's own colours again (the tunic: your player number's colour for the others).",
     "所有部位都恢復遊戲自帶的顏色（束衣：在其他玩家眼裡是你編號對應的顏色）。"},
    {"Default colour", "遊戲自帶的顏色"},
    {"This part back to the game's own colour.", "把這個部位恢復成遊戲自帶的顏色。"},
    {"Back to the list of parts.", "回到部位列表。"},
    {"Preset", "預設"},
    {"Left and Right: the preset colours.", "左右：預設顏色。"},
    {"Mixed", "自訂"},
    {"Colour", "顏色"},
    {"Mix", "調色"},
    {"Red", "紅"},
    {"Green", "綠"},
    {"Blue", "藍"},
    
    {"OoT Remake Randomizer", "OoT Remake 隨機模式"},
    {"Seed", "種子"},
    {"Game folder", "遊戲資料夾"},
    {"OOTRR program", "OOTRR 程式"},
    {"On: the game plays a randomized seed (start a new save for it).", "開啟：遊戲按隨機種子執行（需要開一個新存檔）。"},
    {"Letters and digits. Empty: a new one is made. In co-op the host's seed is everyone's.",
     "字母和數字。留空：自動產生。連線時所有人用房主的種子。"},
    
    {"Only for other game files (1.1.1, with Pack, Banc, Event and System). Empty: the kit's own (romfs beside the game).",
     "只在用別的遊戲檔案時填（1.1.1，含 Pack、Banc、Event、System）。留空用套件自帶的。"},
    {"Only for another OOTRR. Empty: the one the kit brings (tools\\ootrr beside the game).",
     "只在用別的 OOTRR 時填。留空：用工具包自帶的（遊戲旁邊的 tools\\ootrr）。"},
    {"Shuffles chests, dungeon items and rewards (OOTRR). In co-op everyone plays the host's seed and every pickup is shared. A new seed needs a restart of the game, never a game build.",
     "打亂寶箱、迷宮道具和獎勵（OOTRR）。連線共用房主的種子，拾取共享；換種子重啟即可。"},
    
    {"Enemy forms", "敵人形態"},
    {"the co-op mod", "連線模組"},
    {"Always on: use its own On setting.", "常開：請用它自己的開關。"},
    {"Play as the enemies you beat: hold the left stick in (keyboard: Ctrl) to pick one. Off by default. In co-op the host's switch is everyone's.",
     "扮演你打敗過的敵人：按住左搖桿（鍵盤：Ctrl）選一個。預設關閉。連線時以房主的開關為準。"},
    {"On: hold the left stick in to turn into an enemy you have beaten. In co-op the host's switch is everyone's.",
     "開啟：按住左搖桿變成你打敗過的敵人。連線時以房主的開關為準。"},
    {"By {}", "作者：{}"},
    {", version {}", "，版本 {}"},
    {"The order of the mods changed: it counts from the next start.", "模組順序已改變：下次啟動生效。"},
    {"changes at the next start.", "將在下次啟動生效。"},
    
    {"below", "下層"},
    {"above", "上層"},
    {"By", "作者"},
    {", version", "，版本"},
    {"Push to talk: only while you hold", "按鍵說話：只有按住"},
    {"On speakers, not headphones? Push to talk keeps the others' voices from coming back to them through your microphone.", "用喇叭而不是耳機？用按鍵說話可以避免別人的聲音從你的麥克風傳回去。"},
    {". Press to see ", "。按這裡查看"},
    {"yourself.", "自己的情況。"},
    {"what you can do.", "能做些什麼。"},
    {"Open mic: you are heard whenever you speak (silence and quiet noise are not sent).", "自由麥：你說話時大家都能聽到（靜音和輕聲不會發送）。"},
    {", ", "，"},
    {"Host: ", "房主："},
    {"Default", "預設"},
    {"Easy", "簡單"},
    {"Open world", "開放世界"},
    {"Keysanity", "鑰匙亂序"},
    {"Full shuffle", "完全亂序"},
    {"IP address", "IP 位址"},
    {"Port", "連接埠"},
    {"Port when you host", "建房連接埠"},
    {"The UDP port other players reach you on (default 27510). Type a number from 1 to 65535; changing it while hosting restarts hosting: friends join again with the new code.",
     "其他玩家連你的 UDP 連接埠（預設 27510），1 到 65535。開房中改動會重建房間。"},
    {"The host's UDP port (default 27510). Type a number from 1 to 65535.",
     "房主的 UDP 連接埠（預設 27510）。輸入 1 到 65535 之間的數字。"},
    {"The UDP port your game listens on when you host (default 27510). Type a number from 1 to 65535.",
     "你建房時遊戲監聽的 UDP 連接埠（預設 27510）。輸入 1 到 65535 之間的數字。"},
    {"IP address: enter a valid IP address or host name (with optional :port). It was not changed.",
     "IP 位址：請輸入有效的 IP 位址或主機名稱（可附帶 :連接埠），未修改。"},
    {"Port: enter a number from 1 to 65535. It was not changed.",
     "連接埠：請輸入 1 到 65535 之間的數字，未修改。"},
    {"Password", "密碼"},
    {"Password: no spaces, at most 128 characters. It was not changed.",
     "密碼：不能有空格，最多 128 個字元，未修改。"},
    // The boss room's chat notices (lichii/hook/coop_boss.cpp, #50): "<name> took the blue warp".
    {"{} took the blue warp", "{} 進入了藍色傳送光"},
    {"{} left the boss room", "{} 離開了 Boss 房間"},
    // ---- Ours, on top of the co-op release before this one (the tabs, the chat's notices, the
    //      pickup notices, the item and place names) ----
    {"The blade.", "劍身。"},
    {"connection lost, reconnecting", "連線斷了，正在重連"},
    {"connection too slow for the game's traffic, reconnecting", "連線太慢，跟不上遊戲的資料，正在重連"},
    {"the host muted your chat: nobody sees it", "房主封鎖了你的聊天：現在沒人看得到"},
    {"you host now: the Lobby's host controls are yours", "你現在是房主：「大廳」頁的房主操作歸你了"},
    {"Difficulty: could not be sent", "難度：沒能發出去"},
    {"teleport: wait until your game is loaded", "傳送：等你的遊戲載入好"},
    {"teleport: not during a cutscene or a talk", "傳送：過場或對話時不行"},
    {"teleport: not during your boss fight", "傳送：打 Boss 的時候不行"},
    {"teleport: stopped: your game got busy (a load, a cutscene or a fight)", "傳送：已停下：你的遊戲忙起來了（載入、過場或戰鬥）"},
    {"teleport: talk to someone or read a sign within a minute to go there", "傳送：一分鐘內和某人說話或讀一個告示，就能過去"},
    {"teleport: the game did not change scene in time; stopped", "傳送：遊戲沒能及時換場景，已停下"},
    {"teleport: stopped: the new scene did not settle", "傳送：已停下：新場景沒穩定下來"},
    {"teleport: off in this game (LICHII_COOP_TELEPORT=0)", "傳送：本局關掉了（LICHII_COOP_TELEPORT=0）"},
    {"teleport: could not ask (not connected?)", "傳送：問不到對方（沒連上？）"},
    {"teleport: stopped: the connection was lost", "傳送：已停下：連線斷了"},
    {"lobby: not connected", "大廳：沒連上"},
    {"lobby: could not be sent", "大廳：沒能發出去"},
    {"Mods: yours now match the host's", "模組：你的和房主一致了"},
    {"child", "少年"},
    {"adult", "成年"},
    {"Normal", "普通"},
    {"Hard", "困難"},
    {"Custom", "自訂"},
    {" (not scaled)", "（不隨人數）"},
    {"joined as player {}", "已加入：玩家 {}"},
    {"reconnected as player {}", "已重新連上：玩家 {}"},
    {"{} joined", "{} 加入了"},
    {"{} left", "{} 離開了"},
    {"server {}", "伺服器：{}"},
    {"and {} more", "還有 {} 個"},
    {"teleport: next to {}", "傳送：已經到 {} 身邊"},
    {"teleport: asking {} where they are", "傳送：在問 {} 在哪裡"},
    {"teleport: {} is coming to you", "傳送：{} 正在過來"},
    {"teleport: stopped: you left {}", "傳送：已停下：你離開了 {}"},
    {"teleport: stopped: {} left", "傳送：已停下：{} 離開了"},
    {"Difficulty: {} ({} players): life {}%, damage {}%, enemies {}%; bosses: life {}%, damage {}%", "難度 {}（{}人）生命{}% 傷害{}% 敵人{}% · Boss生命{}% 傷害{}%"},
    {"Difficulty: {} ({} player): life {}%, damage {}%, enemies {}%; bosses: life {}%, damage {}%", "難度 {}（{}人）生命{}% 傷害{}% 敵人{}% · Boss生命{}% 傷害{}%"},
    {"Difficulty: {}: life {}%, damage {}%, enemies {}%", "難度 {}：生命{}% 傷害{}% 敵人{}%"},
    {"teleport: going to {} in {}", "傳送：去 {} 所在的 {}"},
    {"teleport: {} has gone on to {}; you are where they were. Type /teleport again to follow", "傳送：{} 已經去了 {}；你到了他剛才的位置。再輸入一次 /teleport 就能跟過去"},
    {"teleport: {} is in {}, a place for {} Link; yours is {}", "傳送：{} 在 {}，那是{}林克去的地方；你這邊是{}"},
    {"teleport: {} is {} Link and you are {}: no teleport to another age's Link", "傳送：{} 是{}林克，你是{}：不能傳送到另一個時代的林克那裡"},
    {"teleport: {} is busy now; you are where they were", "傳送：{} 現在正忙；你到了他剛才的位置"},
    {"teleport: no answer from {}; you are where they were", "傳送：{} 沒回應；你到了他剛才的位置"},
    {"teleport: no answer from {} (an older build, or their game is busy)", "傳送：{} 沒回應（他的版本較舊，或者遊戲正忙）"},
    {"teleport: {} is in a dungeon: you may need its items to get on from there", "傳送：{} 在迷宮裡：要從那裡繼續，可能需要裡面的道具"},
    {"teleport: {} is in {}, a place /teleport cannot load (no start point known there)", "傳送：{} 在 {}，那個地方 /teleport 載入不了（不知道起點）"},
    {"{}: not connected", "{}：沒連上"},
    {"{}: only the host can do that", "{}：只有房主能做"},
    {"{}: could not be sent", "{}：沒能發出去"},
    {"refused: {}", "被拒絕：{}"},
    {"Mods: yours differ from the host's ({}): see the Mods tab", "模組：你的和房主不一樣（{}）：看「模組」頁"},
    {"Mods: player {} ({}) has {} mods unlike yours", "模組：玩家 {}（{}）有 {} 個模組和你不一樣"},
    {"Mods: player {} has {} mods unlike yours", "模組：玩家 {} 有 {} 個模組和你不一樣"},
    {"Mods: player {} has {} mod unlike yours", "模組：玩家 {} 有 {} 個模組和你不一樣"},
    {"Mods: player {} ({}) has {} mod unlike yours", "模組：玩家 {}（{}）有 {} 個模組和你不一樣"},
    {"{} got the {} - you got one too!", "{} 拿到了{} —— 你也得到了一個！"},
    {"{} got the {} - you got them too!", "{} 拿到了{} —— 你也得到了！"},
    {"{} got the {}", "{} 拿到了{}"},
    {"{} found a Small Key ({}) - the group has {}", "{} 找到一把小鑰匙（{}）—— 隊伍現在有 {} 把"},
    {"{} got the map ({})", "{} 拿到了地圖（{}）"},
    {"{} got the compass ({})", "{} 拿到了指南針（{}）"},
    {"{} got the Boss Key ({})", "{} 拿到了 Boss 鑰匙（{}）"},
    {"{} got a Heart Container - your max health went up", "{} 得到一顆心之容器 —— 最大生命值提升了"},
    {"{} got a Heart Container", "{} 得到一顆心之容器"},
    {"{} got a Gold Skulltula token ({})", "{} 得到一枚金色骷髏蜘蛛徽章（{}）"},
    {"{} learned {}", "{} 學會了{}"},
    {"Synced with the group: {}", "已與隊伍同步：{}"},
    {"{} loaded a save - the group follows it ({} changed)", "{} 載入了存檔 —— 隊伍跟著切換（{} 項變化）"},
    {"...and {} more from the group", "……還有 {} 條隊伍的消息"},
    {"items", "道具"},
    {"songs", "歌曲"},
    {"keys", "鑰匙"},
    {"maps and compasses", "地圖和指南針"},
    {"heart containers", "心之容器"},
    {"tokens", "徽章"},
    {"other things", "其他東西"},
    {"Someone", "某人"},
    {"Pocket Cucco", "口袋咕咕雞"},
    {"Pocket Egg", "口袋蛋"},
    {"Bomb Bag Small", "小炸彈袋"},
    {"Bomb Bag Medium", "中炸彈袋"},
    {"Bomb Bag Large", "大炸彈袋"},
    {"Bombchus", "炸彈鼠"},
    {"Piece of Heart", "心之碎片"},
    {"Heart Container", "心之容器"},
    {"Small Key", "小鑰匙"},
    {"Boss Key", "Boss 鑰匙"},
    {"Longshot", "長鉤索"},
    {"Boomerang", "迴旋鏢"},
    {"Lens of Truth", "真實之鏡"},
    {"Magic Bean", "魔法豆"},
    {"Magic Bean Pack", "魔法豆袋"},
    {"Mask Keaton", "基頓面具"},
    {"Mask Skull", "骷髏面具"},
    {"Mask Spooky", "恐怖面具"},
    {"Mask Gerudo", "格魯德面具"},
    {"Mask Truth", "真實面具"},
    {"Mask Zora", "佐拉面具"},
    {"Mask Goron", "哥隆面具"},
    {"Mask Bunny", "兔子頭巾"},
    {"Weird Egg", "奇怪的蛋"},
    {"Chicken", "咕咕雞"},
    {"Zelda Letter", "薩爾達的信"},
    {"Weird Bottle", "奇怪的瓶子"},
    {"Empty Bottle", "空瓶"},
    {"Red Potion", "紅藥水"},
    {"Green Potion", "綠藥水"},
    {"Blue Potion", "藍藥水"},
    {"Fairy", "妖精"},
    {"Fish", "魚"},
    {"Milk", "牛奶"},
    {"Rutos Letter", "露多公主的信"},
    {"Poacher's Saw", "盜獵者的鋸"},
    {"Broken Goron's Sword", "折斷的大哥隆之劍"},
    {"Prescription", "處方"},
    {"Eyeball Frog", "眼球蛙"},
    {"Eyedrops", "眼藥水"},
    {"Claim Check", "取貨單"},
    {"Ocarina", "陶笛"},
    {"Stick", "木棒"},
    {"Nut", "堅果"},
    {"Bean", "豆子"},
    {"Hammer", "鎚子"},
    {"Slingshot", "彈弓"},
    {"Bow", "弓"},
    {"Arrow", "箭"},
    {"Scale", "鱗"},
    {"Gauntlet", "護手"},
    {"Shield", "盾"},
    {"Sword", "劍"},
    {"Stone", "寶石"},
    {"Medal", "徽章"},
    {"Fire", "火"},
    {"Ice", "冰"},
    {"Light", "光"},
    {"Forest", "森"},
    {"Water", "水"},
    {"Shadow", "暗"},
    {"Spirit", "魂"},
    {"Fairy Slingshot", "妖精彈弓"},
    {"Fairy Bow", "妖精弓"},
    {"Fire Arrows", "火箭"},
    {"Ice Arrows", "冰箭"},
    {"Light Arrows", "光箭"},
    {"Fairy Ocarina", "妖精陶笛"},
    {"Ocarina of Time", "時之陶笛"},
    {"Bombs", "炸彈"},
    {"Deku Nuts", "德庫堅果"},
    {"Deku Seeds", "德庫種子"},
    {"Deku Sticks", "德庫木棒"},
    {"Megaton Hammer", "巨力鎚"},
    {"Nayru's Love", "娜露之愛"},
    {"Din's Fire", "汀之炎"},
    {"Farore's Wind", "法羅之風"},
    {"Silver Scale", "銀鱗"},
    {"Golden Scale", "金鱗"},
    {"Kokiri's Emerald", "科吉里的翠玉"},
    {"Goron's Ruby", "哥隆的紅玉"},
    {"Zora's Sapphire", "佐拉的藍玉"},
    {"Forest Medallion", "森之徽章"},
    {"Fire Medallion", "火之徽章"},
    {"Water Medallion", "水之徽章"},
    {"Shadow Medallion", "暗之徽章"},
    {"Spirit Medallion", "魂之徽章"},
    {"Light Medallion", "光之徽章"},
    {"Gerudo Membership Card", "格魯德會員卡"},
    {"Giant's Knife", "巨人的小刀"},
    {"Hover Boots", "浮空靴"},
    {"Iron Boots", "鐵靴"},
    {"Silver Gauntlets", "銀護手"},
    {"Golden Gauntlets", "金護手"},
    {"Zelda's Lullaby", "薩爾達的搖籃曲"},
    {"Epona's Song", "艾波娜之歌"},
    {"Saria's Song", "薩莉亞之歌"},
    {"Sun's Song", "太陽之歌"},
    {"Song of Time", "時之歌"},
    {"Scarecrow's Song", "稻草人之歌"},
    {"Minuet of Forest", "森之小步舞曲"},
    {"Bolero of Fire", "火之波麗露"},
    {"Serenade of Water", "水之小夜曲"},
    {"Nocturne of Shadow", "暗之夜曲"},
    {"Requiem of Spirit", "魂之安魂曲"},
    {"Prelude of Light", "光之前奏曲"},
    {"Deku Tree", "德庫大樹"},
    {"Dodongo's Cavern", "多多哥洞窟"},
    {"Jabu-Jabu's Belly", "加布加布大人腹中"},
    {"Ganon's Castle", "加農城堡"},
    {"got the {} - you got one too!", "拿到了{} —— 你也得到了一個！"},
    {"got the {} - you got them too!", "拿到了{} —— 你也得到了！"},
    {"got the {}", "拿到了{}"},
    {"found a Small Key ({})", "找到一把小鑰匙（{}）"},
    {"got the map ({})", "拿到了地圖（{}）"},
    {"got the compass ({})", "拿到了指南針（{}）"},
    {"got the Boss Key ({})", "拿到了 Boss 鑰匙（{}）"},
    {"got a Heart Container", "得到一顆心之容器"},
    {"got a Gold Skulltula token ({})", "得到一枚金色骷髏蜘蛛徽章（{}）"},
    {"learned {}", "學會了{}"},
    {", the ", "、"},
    {", ", "，"},
    {" - you got one too!", " —— 你也得到了一個！"},
    {" - you got them too!", " —— 你也得到了！"},
    {" - your max health went up", " —— 最大生命值提升了"},
    {" - the group has {}", "—— 隊伍現在有 {} 把"},
    {"{} opened a chest", "{} 打開了一個寶箱"},
    {"{} got the heart container for everyone", "{} 拿到了心之容器，人人有份"},
    {"Goron's Bracelet", "哥隆手環"},
    {"Child's Clothes", "小孩的衣服"},
    {"Amiibo Mask", "Amiibo 面具"},
    {"Ruto's Letter", "露多公主的信"},
    {"Arrows", "箭"},
    {"Small Quiver", "小箭袋"},
    {"Medium Quiver", "中箭袋"},
    {"Large Quiver", "大箭袋"},
    {"Small Bullet Bag", "小彈丸袋"},
    {"Medium Bullet Bag", "中彈丸袋"},
    {"Large Bullet Bag", "大彈丸袋"},
    {"Small Nut Bag", "小堅果袋"},
    {"Medium Nut Bag", "中堅果袋"},
    {"Large Nut Bag", "大堅果袋"},
    {"Small Stick Bag", "小木棒袋"},
    {"Medium Stick Bag", "中木棒袋"},
    {"Large Stick Bag", "大木棒袋"},
    {"Child's Wallet", "小孩錢包"},
    {"Adult's Wallet", "大人錢包"},
    {"Giant's Wallet", "巨人錢包"},
    {"Stone of Agony", "痛苦之石"},
    {"Alarm Cucco", "警報咕咕雞"},
    {"Cojiro", "可吉羅"},
    {"Odd Mushroom", "奇怪蘑菇"},
    {"Odd Potion", "奇怪藥水"},
    {"Scrub's Business Seed", "德庫商人的種子"},
    {"Kokiri Boots", "科吉里靴"},
    {"Magic Meter", "魔法槽"},
    {"Double Magic Meter", "雙層魔法槽"},
    {"Double Defense", "雙層防禦"},
    {"Amiibo", "Amiibo"},
    {"Co-op Settings", "連線設定"},
    {"Options", "選項"},
    {"Colours", "顏色"},
    {"2 players", "2 人"},
    {"Solo", "單人"},
    {"Locked: beat Ganon", "未解鎖：擊敗加農"},
    {"Beat Ganon to unlock it: then play again with the hearts you had and tougher enemies.", "擊敗加農後解鎖：之後可以用當時的心數重玩，敵人也更強。"},
    {"Solo: your own saves. Multiplayer: a separate set of saves for playing together (made from your solo saves the first time), so co-op progress never mixes with your own. When you join a friend from the title screen you play the host's save, copied beside your multiplayer saves; your saves are not touched. Switched on the title screen with no file loaded.", "單人：用你的存檔。連線：獨立的連線存檔（首次由單人檔產生），你自己的不受影響。"},
    {"Start a new file with this on: you keep your {} hearts, and enemies and bosses get 50% more life and 25% more damage for each level (up to NG+ {} now). In a game you host your level counts for everyone. Off: the game as it is.", "開啟後新開檔：保留 {} 顆心，每級敵人生命 +50%、傷害 +25%（最高 NG+ {}）。"},
    {"Press Leave, then join again.", "按「離開」，然後再加入一次。"},
    {"Press Leave.", "按「離開」。"},
    {"wrong join password", "加入密碼不對"},
    {"this host asks for its join password on its own network too", "這個房主在自己的網路上也要加入密碼"},
    {"wrong game build", "遊戲版本不一致"},
    {"server full", "房間滿了"},
    {"name taken", "名字被佔了"},
    {"bad name", "名字不合法"},
    {"wrong protocol version", "協定版本不一致"},
    {"the host took you out of the game", "房主把你踢出了遊戲"},
    {"the host banned you from this game", "房主在這個房間封禁了你"},
    // (the refusal's full sentence: see the Simplified table)
    {"wrong protocol version: this game and the server are different releases; run Update.bat in every kit, the host's too",
     "協定版本不一致：遊戲和伺服器不是同一版本；請在每份套件裡都執行 Update.bat，房主的也要"},
    {"wrong join password: ask the host for it, then start Join.bat again and type it",
     "加入密碼不對：向房主要密碼，然後重新啟動 Join.bat 輸入"},
    {"this host asks for its join password on its own network too: type the password the host sent you, then join again",
     "這個房主在自己的網路上也要加入密碼：輸入房主傳給你的密碼，再加入一次"},
    {"the host took you out of the game: you can join again", "房主把你踢出了遊戲：可以再加入"},
    {"the host banned you from this game: you cannot join it again until the host stops hosting",
     "房主在這個房間封禁了你：房主停止建立房間後，你才能再加入"},
    {"the server did not ask for the join password, so the game did not join it unencrypted (every session has a password and is encrypted): the host's server is an older build, or someone on the way answered for it",
     "伺服器沒有索取加入密碼，所以遊戲沒有以未加密的方式連入（每個房間都有密碼並且加密）：房主的伺服器是舊版本，或者途中有程式替它應答了"},
    {"the host restarted its server (it has a new join password now): ask the host for the new invite, then start Join.bat again with it",
     "房主重啟了伺服器（現在有新的加入密碼）：向房主要新的邀請，然後重新用新密碼啟動 Join.bat"},
    {"unknown reason", "未知原因"},
    {"{} items", "{} 件道具"},
    {"{} songs", "{} 首歌曲"},
    {"{} keys", "{} 把鑰匙"},
    {"{} maps and compasses", "{} 份地圖和指南針"},
    {"{} heart containers", "{} 顆心之容器"},
    {"{} tokens", "{} 枚徽章"},
    {"{} other things", "{} 樣其他东西"},
    {"Your friend's game turned this one away: {}", "朋友的房間拒絕了這次加入：{}。"},
    // (public games, 0.11.8)
    {"Game", "遊戲"},
    {"Private game", "私人遊戲"},
    {"Public game", "公開遊戲"},
    {"Official public game", "官方公開遊戲"},
    {"Public games", "公開遊戲"},
    {"Page", "頁"},
    {"Turn the page", "翻頁"},
    {"Left and Right (or A) turn the page of games.", "左右鍵（或A）翻到上一頁或下一頁的遊戲。"},
    {"Public games ({})", "公開遊戲（{}）"},
    {"Private game (the default): friends join with your code or room name and the password. Nobody else can join.", "私人遊戲（預設）：朋友用你的代碼或房間名加上密碼加入。其他人無法加入。"},
    {"Public game: shows in Public games and anyone can join, no password. Only through the game list's server, so players never see your internet address. Kick or ban players from the Lobby tab. Players can change the shared progress of the save you host from.", "公開遊戲：任何人無需密碼可加入；只經列表伺服器，看不到你的 IP。可在「大廳」踢人。"},
    {"Applies at your next Host: stop hosting, then start again.", "下次建立房間時生效：先停止，再重新建立。"},
    {"Your public game's name in Public games: 3 to 24 letters, digits, - or _. A ready one is offered; change it if you like.", "你的公開遊戲的名字：3 到 24 個字母、數字、- 或 _，已給現成的一個，可改。"},
    {"Starts a public game on this PC: it shows in Public games, and anyone can join without a password.", "在這台電腦上開始公開遊戲：它會顯示在「公開遊戲」中，任何人無需密碼即可加入。"},
    {"No public games right now. Host one and choose Public game.", "現在沒有公開遊戲。建立一個，並選擇「公開遊戲」。"},
    {"Can't reach the game list. Check your internet connection, then press Refresh.", "無法連線遊戲列表。請檢查網路連線，然後按「重新整理」。"},
    {"No network here. Check your internet connection, then press Refresh.", "這裡沒有網路。請檢查網路連線，然後按「重新整理」。"},
    {"The game list's server in Co-op Settings (Relay) is not right. Clear it to use the kit's own.", "連線設定中的遊戲列表伺服器（中轉）不正確。清空它即可使用套件內建的。"},
    {"Needs the host's password", "需要房主的密碼"},
    {"Needs an update: this game is newer than yours", "需要更新：這個遊戲比你的版本新"},
    {"Another version: the host needs to update", "版本不同：房主需要更新"},
    {"Full", "已滿"},
    {"Looking for public games...", "正在尋找公開遊戲……"},
    {"Refresh list", "重新整理列表"},
    {"Press to join: no password needed.", "按下即可加入：無需密碼。"},
    {"Press, then type the host's password.", "按下後輸入房主的密碼。"},
    {"Asks the game list again now.", "立即重新取得遊戲列表。"},
    {"Asking the game list again...", "正在重新取得遊戲列表……"},
    {"Type the host's password on the Multiplayer tab.", "請在「多人遊戲」頁輸入房主的密碼。"},
    {"This game needs the host's password. Type it, then Join.", "這個遊戲需要房主的密碼。輸入後按「加入」。"},
    {"Connecting...", "連線中…"},
    {"In a session", "已在房間中"},
    {"Copy answer code", "複製邀請碼"},
    {"Copy invite code", "複製邀請碼"},
    {"Room: coming...", "房間：準備中…"},
    {"Session details", "房間詳情"},
    {"Players (just you)", "人數：只有你"},
    {"A again: stop hosting", "再按A：停止開房"},
    {"A again: leave", "再按A：離開"},
    {"Leave (not in a session)", "離開（不在房間中）"},
    {"Players: coming...", "人數：讀取中…"},
    {"Not in a session", "不在房間中"},
    {"Started with the game", "連線隨遊戲啟動"},
    {"Restart the game to change it", "重新啟動遊戲才能更改"},
    {"In a session already", "已在房間中"},
    {"Turned away: Leave first", "被拒：先離開"},
    // menu-parity-0119: Co-op settings' host rows, and the pause tab's rows that had no line
    {"Approve joins", "入場審核"},
    {"Gold Skulltulas", "金色骷髏蜘蛛"},
    {"Shared", "共享"},
    {"Not shared", "不共享"},
    {"This game: Shared.", "本局：共享。"},
    {"This game: Not shared.", "本局：不共享。"},
    // The Gold Skulltulas row's help, joined (coop_pause_menu.cpp HostRuleLines).
    {"Applies at your next Host: stop hosting, then start again. This game: Shared.", "下次建立房間時生效：先停止，再重新建立。本局：共享。"},
    {"Your own setting for the next game you host; the game you are in keeps its host's. This game: Shared.",
     "你下次開房時使用的設定；目前所在的房間沿用房主的設定。本局：共享。"},
    {"Applies at your next Host: stop hosting, then start again. This game: Not shared.", "下次建立房間時生效：先停止，再重新建立。本局：不共享。"},
    {"Your own setting for the next game you host; the game you are in keeps its host's. This game: Not shared.",
     "你下次開房時使用的設定；目前所在的房間沿用房主的設定。本局：不共享。"},
    {"Shared: a kill drops the token in every game, and one pickup counts once for everyone. Applies at your next Host.", "共享：擊敗後每位玩家的遊戲中都會掉落徽章，一人拾取即為所有人計數一次。下次開房時生效。"},
    {"Not shared: a race. Each player's Gold Skulltulas, tokens and count are their own. Applies at your next Host.", "不共享：競速模式。每位玩家的金色骷髏蜘蛛、徽章和計數各自獨立。下次開房時生效。"},
    {"PvP", "玩家互傷"},
    {"Down but not out", "倒地復活"},
    {"Bleed-out time", "倒地時限"},
    {"Revive hold", "復活按住"},
    {"Revive hearts", "復活心數"},
    {"Only the host changes this; it shows what the host chose.", "只有房主能更改此項；這裡顯示房主的選擇。"},
    {"Your own setting for the next game you host; the game you are in keeps its host's.",
     "你下次開房時使用的設定；目前所在的房間沿用房主的設定。"},
    {"On: each player who asks to join waits until you let them in or refuse them (Let in on Your game, or /allow and /deny in the chat). Applies at your next Host.", "開啟：申請加入的人要等你放行或拒絕（「你的房間」或聊天 /allow、/deny）。"},
    {"On: sword hits, arrows and other attacks hurt the other players too, both ways. In a game you host it changes at once for everyone (as /pvp on and /pvp off); else it is used at your next Host.", "開啟：劍、箭等攻擊也會傷到其他玩家，雙向生效，開房即對所有人生效。"},
    {"Set while you host: these rules are the session's, and each game starts with them on.", "開房時設定：這些規則屬於本次連線，每局開始時預設開啟。"},
    {"On: a player who loses their last heart goes down and crawls instead of a Game Over, and another player holds A beside them to revive them (as /dbno on and /dbno off).", "開啟：沒心的玩家倒地爬行而非死亡，他人在旁按住 A 救起。對全房間生效。"},
    {"How long a downed player has before the Game Over if nobody revives them (10 to 240 seconds, as /dbno time).", "倒地的玩家無人復活時，距離遊戲結束的時間（10到240秒，同 /dbno time）。"},
    {"How long A is held beside a downed player to revive them (0.5 to 10 seconds, as /dbno hold).", "在倒地玩家旁邊按住A復活所需的時間（0.5到10秒，同 /dbno hold）。"},
    {"The hearts a revived player gets back (0.5 to 20, as /dbno hearts).", "被復活的玩家恢復的心數（0.5到20，同 /dbno hearts）。"},
    {"Sent: the chat says what changed.", "已發送：聊天會說明改了什麼。"},
    {"Hosting: open Your game", "開房中：打開你的房間"},
    {"Password: if it asks", "密碼：如需要"},
    {"Password: ", "密碼："},   // (the Join view's password field while typed, still empty)
    {"Turned away: why", "被拒：原因"},
    {"Join this game", "加入這個遊戲"},
    {"They left the session", "他離開了房間"},
    {"This is you", "這是你"},
    {"Hear their voice again", "恢復他的語音"},
    {"Mute their voice (you)", "屏蔽他的語音（自己）"},
    {"Show their chat again", "恢復他的聊天"},
    {"Mute their chat (you)", "屏蔽他的聊天（自己）"},
    {"Host controls", "房主管理"},
    {"Unmute voice for all", "全房恢復語音"},
    {"Mute voice for all", "全房屏蔽語音"},
    {"Unmute chat for all", "全房恢復聊天"},
    {"Mute chat for all", "全房屏蔽聊天"},
    {"Nobody asks to join", "沒人申請加入"},
    {"Paste answer code", "貼上邀請碼"},
    {"Paste code and join", "貼上邀請碼並加入"},
    {"A to type its name", "按A輸入名字"},
    {"Join this room", "加入這個房間"},
    {"Join room: no relay set", "加入房間：未設中轉"},
    {"Join the last game again", "再次加入上次的房間"},
    {"Show join password", "顯示加入密碼"},
    {"Copy network address", "複製同一網路那一行"},
    {"Copy VPN address", "複製 VPN 那一行"},
    {"Host again", "重新開房"},
    {"Waiting for the host", "等待房主"},
    {"Password: A to type it", "密碼：按A輸入"},
    {"Room: A to type its name", "房間：按A輸入名字"},
    {"Room: {}", "房間：{}"},
    {"Copy room: {}", "複製房間：{}"},
    {"Players ({})", "人數：{}"},
    {"Let in {}", "放行 {}"},
    {"Let in {} (+{})", "放行 {}（+{}）"},
    {"More players ({}/{})", "更多玩家（{}/{}）"},
    {"Local games ({})", "本機房間（{}）"},
    {"Online games ({})", "線上房間（{}）"},
    {"Next page ({}/{})", "下一頁（{}/{}）"},
    {"Password: {}", "密碼：{}"},
    {"Teleport to {}", "傳送到 {}"},
    {"Kick {}", "踢出 {}"},
    {"A again: kick {}", "再按A：踢出 {}"},
    {"A again: ban {}", "再按A：封禁 {}"},
    {"Refuse {}", "拒絕 {}"},
    {"+{} more ask", "還有 {} 人申請"},
    {"Join {}", "加入 {}"},
    {"Joined {}", "已加入 {}"},
    {"With {}", "與 {}"},
    {"teleport: {} is busy (loading, a cutscene, a talk or in the air); try again soon", "傳送：{} 正忙（讀盤、過場、對話或空中）；稍後再試"},
    {"teleport: {} said no", "傳送：{} 拒絕了"},
    {"teleport: {} is in a boss fight; no teleport there", "傳送：{} 正在打 BOSS；那裡不能傳送"},
    {"teleport: {} is not in the game", "傳送：{} 不在遊戲裡"},
    {"teleport: {} refused (reason {})", "傳送：{} 拒絕了（原因 {}）"},
    {"The host only, when a player asks to join (approve_joins = on in coop-options.ini): lets them in (the one who asked first, or by name). Add always to let them in without asking until you stop hosting.", "僅房主：有玩家申請時（approve_joins = on）放行或拒絕；加 always 免再問。"},
    {"The host only: turns away the player who asks to join. Add always to keep them out until you stop hosting.", "僅房主：拒絕申請加入的玩家。加 always 則直到你停止開房都把他擋在外面。"},
    {"The host's save is coming: load a save once the chat says Success.", "房主的存檔馬上到：等聊天顯示 Success 再載入存檔。"},
    {"You joined with a file loaded: the host's save is coming. To play from the host's progress, go back to the title and load a save once the chat says Success.", "你帶著存檔加入：房主的存檔馬上到。想用房主進度，回標題等 Success 再載入。"},
    {"The host's save came, but this game could not switch to it (see the log): play your own save.", "房主的存檔到了，但這個遊戲切不過去（見日誌）：先玩你自己的存檔。"},
    {"The host's save could not be written (see the log): play your own save.", "房主的存檔寫不進去（見日誌）：先玩你自己的存檔。"},
    {"The host's save came damaged; it is sent again after the host's next save.", "房主的存檔到了但已損壞；房主下次存檔後會重發。"},
    {"The host's save could not be read (see the log): play your own save, or join again.", "房主的存檔讀不出來（見日誌）：先玩你自己的存檔，或重新加入。"},
    {"With {} players", "與 {} 人"},
    {"With {} player", "與 {} 人"},
    {"Looking for games...", "正在找房間…"},
    {"Play in a friend's game or a public game. You play on their save.", "加入朋友的房間或公開房間。你在他們的存檔裡遊玩。"},
    {"Start a game on this PC; your friends join it. They play on your save.", "在這台電腦上建立房間，朋友加入。他們在你的存檔裡遊玩。"},
    {"Your name, voice, chat key, controller, map.", "你的名字、語音、聊天鍵、控制器、地圖。"},
    {"Back to the title.", "返回標題畫面。"},
    {"Joins the last game you were in, with the same code, while your friend still hosts it.", "用同一個邀請碼加入你上次所在的房間（朋友還開著的話）。"},
    {"Public", "公開"},
    {"Private", "私人"},
    {"Public, password", "公開，需密碼"},
    {"Who can join", "誰能加入"},
    {"Code", "邀請碼"},
    {"Press again", "再按一次"},
    {"Enter a code or address", "輸入邀請碼或位址"},
    {"Paste a code", "貼上邀請碼"},
    {"Type an address", "輸入位址"},
    {"A: Join   B: Back   Y: Refresh", "A：加入   B：返回   Y：重新整理"},
    {"A friend's code, or a room name, IP or PC name.   B: Back   Y: Refresh", "朋友的邀請碼，或房間名、IP 或電腦名。   B：返回   Y：重新整理"},
    {"The host sees it on their Hosting screen. Type it with the on-screen keys, or on the keyboard.", "房主會在他的開房畫面看到它。用「字母」輸入，或用鍵盤。"},
    {"Joins the game with this password.", "用這個密碼加入房間。"},
    {"Your friend sees the code on their Host screen. Copy it, then press A here.", "朋友會在他的開房畫面看到邀請碼。複製後在這裡按 A。"},
    {"A room name, an IP address or a PC name, typed with the on-screen keys or on the keyboard.", "房間名、IP 位址或電腦名，用「字母」輸入或用鍵盤。"},
    {"The host's join password, if their game has one.", "房主的加入密碼（如果他的房間設了的話）。"},
    {"Paste a code or type an address first.", "請先貼上邀請碼或輸入位址。"},
    {"Private: friends join with the code you send. Public: listed in Join a game.", "私人：朋友用你發的邀請碼加入。公開：顯示在「加入房間」裡。"},
    {"Your game's name in Join a game: 3 to 24 letters, digits, - or _.", "你的房間在「加入房間」裡的名稱：3 到 24 個字母、數字、- 或 _。"},
    {"You are in a friend's game: leave it first (Join a game).", "你在朋友的房間裡：請先離開（「加入房間」）。"},
    {"Starts your game on this PC. They play on your save.", "在這台電腦上開房。他們在你的存檔裡遊玩。"},
    {"Room  {}", "房間  {}"},
    {"Page {}/{}", "第 {}/{} 頁"},
    {"Your friend types it after picking your game. A shows it.", "朋友選了你的房間後輸入它。按 A 顯示。"},
    {"For friends on your home network: copies one line they paste in Enter a code.", "給同一家庭網路的朋友：複製一行，他在「輸入邀請碼或位址」裡貼上。"},
    {"Only when your friend's game shows an answer code: copy it, then press A here.", "只在朋友的房間顯示回覆碼時用：複製後在這裡按 A。"},
    {"Ends your game for everyone in it. Back keeps it going.", "為房裡所有人結束房間。「返回」則繼續開著。"},
    {"Not started with Start Squadala: close the game and start the kit with Start Squadala.", "未透過 Start Squadala 啟動：請關閉遊戲，用 Start Squadala 啟動工具包。"},
    {"Asking the relay...", "正在詢問中轉…"},
    {"No network here", "這裡沒有網路"},
    {"No relay set", "未設中轉"},
    {"Go back to the title screen first: the saves switch there.", "先回標題畫面：存檔是在那裡切換的。"},
    {"Leave the multiplayer game first: the saves switch with no session.", "先離開連線房間：不在房間時才切換存檔。"},
    {"Multiplayer saves: load a save to play them.", "連線存檔：載入一個存檔來玩。"},
    {"Solo saves: load a save to play them.", "單人存檔：載入一個存檔來玩。"},
    {"Multiplayer saves.", "連線存檔。"},
    {"Solo saves.", "單人存檔。"},
    {"Saves can only be switched in this game's own menu.", "存檔只能在本遊戲自己的選單裡切換。"},
    {"The game has not opened its saves yet.", "遊戲還沒開啟存檔。"},
    {"The multiplayer saves could not be made (see the log).", "建不了連線存檔（見日誌）。"},
    {"The saves could not be switched (see the log).", "存檔切換不了（見日誌）。"},
    {"Resync from host: only a guest in a session can ask for the host's save.", "重新取得房主存檔：只有在房間裡的客人能要。"},
    {"Resync from host: the host's save is already on its way.", "重新取得房主存檔：房主的存檔已經在路上。"},
    {"Resync from host: the host's save is coming. Go back to the title and load it once the chat says Success.", "重新取得房主存檔：房主的存檔馬上到。回標題畫面，等聊天顯示 Success 再載入。"},
    {"Resync from host: the host's save is coming. Load a save once the chat says Success.", "重新取得房主存檔：房主的存檔馬上到。等聊天顯示 Success 再載入存檔。"},
    {"Resync from host: this game cannot switch its save folder (see the log).", "重新取得房主存檔：這個遊戲切不了存檔目錄（見日誌）。"},
    {"Co-op did not start.", "連線沒有啟動。"},
    {"Co-op came with the game's start: start the game again to change it.", "連線是隨遊戲啟動的：想改就重啟遊戲。"},
    {"Copy your friend's code first, then choose Paste code and join.", "先複製朋友的邀請碼，再選「貼上邀請碼並加入」。"},
    {"No last game to join again: paste your friend's code.", "沒有上次的房間可回：貼上朋友的邀請碼。"},
    {"That answer code was taken.", "已接受邀請碼。"},
    {"The server is not up yet", "伺服器還沒起來"},
    {"No VPN address found", "找不到 VPN 位址"},
    {"No network address found", "找不到網路位址"},
    {"No relay is set in coop-options.ini (relay = ...), so a room name has nowhere to be found. Ask your host for their whole room@relay line and paste it.", "coop-options.ini 沒設中轉（relay = ...），房名找不到。向房主要 room@relay 整行。"},
    {"The clipboard could not be read: no clipboard tool. Press Ctrl+V while typing, install wl-clipboard (Wayland) or xclip (X11), or type the code.", "讀不了剪貼簿：裝 wl-clipboard（Wayland）或 xclip（X11），或打字時按 Ctrl+V。"},
    {"The clipboard could not be read: no clipboard tool. Press Ctrl+V here, or install wl-clipboard (Wayland) or xclip (X11), then press this again.", "讀不了剪貼簿：裝 wl-clipboard（Wayland）或 xclip（X11），或在此按 Ctrl+V。"},
    {"No clipboard here", "這裡沒有剪貼簿"},
    {"The host's progress did not finish arriving. If keys or dungeon items look wrong, use Resync from host in the Lobby tab.", "房主的進度沒傳完。鑰匙或迷宮道具不對的話，在大廳頁用「重新取得房主存檔」。"},
    {"Co-op: {} player", "連線：{} 人"},
    {"Co-op: {} players", "連線：{} 人"},
    {"Other version", "版本不同"},
    {"The answer code was taken.", "已接受邀請碼。"},
    {"The clipboard could not be read: copy the text again, then Paste.", "讀不了剪貼簿：重新複製文字，再按「貼上」。"},
    {"The clipboard has no text.", "剪貼簿裡沒有文字。"},
    {"The clipboard has no text this setting can take.", "剪貼簿裡沒有這項設定能用的文字。"},
    {"No room left in this field.", "這一欄放不下了。"},
    {"That is not a value this setting can have.", "這項設定不接受這個值。"},
    {"teleport: that is you", "傳送：那就是你"},
    {"teleport: nobody else is here", "傳送：這裡沒有別人"},
    {"teleport: could not move Link (no Link yet, or boss rooms are off: LICHII_COOP_BOSS=0)", "傳送：沒能移動林克（還沒有林克，或關了 BOSS 房間：LICHII_COOP_BOSS=0）"},
    {"teleport: the game did not start the map change; stand on firm ground (not in the air or the water) and type /teleport again", "傳送：遊戲沒有開始換地圖；站在實地上（別在空中或水裡）再輸入一次 /teleport"},
    {"The text was longer than this setting takes ({}): the end was left out.", "文字比這項設定能放的長（{}）：末尾被截掉了。"},
    {"That text is longer than this setting takes ({}): nothing was changed.", "文字比這項設定能放的長（{}）：沒有改動。"},
    {"Microphone", "麥克風"},
    {"New Game+", "新遊戲+"},
    {"Saves", "存檔"},
    {"New Game+ off.", "新遊戲+：關"},
    {"New Game+ {}: start a new file to play it (your hearts carry over).", "新遊戲+ {}：開個新存檔才能玩（心數會帶過去）。"},
    {"Left and Right: less or more of it, {} a press (0 to 255).", "左右鍵：調小或調大，每按一次 {}（0 到 255）。"},
    {"The microphone your voice is recorded from. Default: the one Longshot's Insert menu chooses (Gameplay: Microphone), the Ocarina's too. Left and Right go through the microphones plugged in now. One unplugged: the others hear nothing until it is back.", "錄音用的麥克風。預設跟隨遊戲設定的麥克風；陶笛也用它。左右鍵試選。"},
    // (0.11.8's screens, DrHammer79's PR #308: the Multiplayer page, co-op's menu, the Original game switch)
    {"Co-op failed", "連線失敗"},
    {"Turned away", "被拒"},
    {"Starting to host...", "正在開房…"},
    {"Browse games", "瀏覽房間"},
    {"Let in: answer code", "放行：回應碼"},
    {"Settings and look", "設定與外觀"},
    {"Click again to stop", "再點一次停止"},
    {"Click again to leave", "再點一次離開"},
    {"Hosting: {}", "房間中：{}"},
    {"just you", "只有你"},
    {"This network", "本網路"},
    {"Search: A to type", "搜尋：按A輸入"},
    {"Room or IP: A to type", "房間或IP：按A輸入"},
    {"A to type", "按A輸入"},
    {"Hide join password", "隱藏加入密碼"},
    {"Change join password", "更改加入密碼"},
    {"Not hosting", "沒在開房"},
    {"Could not start", "沒能開始"},
    {"Refresh", "重新整理"},
    {"None match the search or Show", "沒有符合搜尋或「顯示」的房間"},
    {"No relay set: A to type one", "未設中轉：按A輸入"},
    {"Online", "線上"},
    {"Forward the port to this PC", "把連接埠轉發到這台電腦"},
    {"Only this network can join", "只有本網路能加入"},
    {"Strict router: try a relay", "路由器嚴格：試試中轉"},
    {"Room", "房間"},
    {"Invite code", "邀請碼"},
    {"Coming...", "即將產生…"},
    {"Players in", "已加入人數"},
    {"None", "無"},
    {"Hidden", "已隱藏"},
    {"Asking to join", "申請加入"},
    {"List my room", "公開列出我的房間"},
    {"Auto-rejoin", "自動重連"},
    {"Trying...", "重試中…"},
    {"Release", "版本"},
    {"Join password", "加入密碼"},
    {"New join password", "新的加入密碼"},
    {"Relay", "中轉"},
    {"Search", "搜尋"},
    {"Your room name", "你的房間名"},
    {"Room name", "房間名"},
    {"Letter", "字母"},
    {"Delete", "刪除"},
    {"Space", "空格"},
    {"Open games", "可加入的房間"},
    {"This version", "同一版本"},
    {"All games", "全部房間"},
    {"Most players", "人多的在前"},
    {"Fewest players", "人少的在前"},
    {"Name", "按名稱"},
    {"Your join password: friends type it with your room name or address. A shows it in groups of five, A again hides it. Share it in DMs only.", "你的加入密碼：朋友輸入房間名或位址時一起填。按A五字一組顯示，再按隱藏。"},
    {"Allow", "放行"},
    {"Refuse", "拒絕"},
    {"A new join password, typed on the keyboard; Enter gives it to your game. Players who join from now on need it; players already in stay. No spaces, at most 128 characters.", "新加入密碼，鍵盤輸入後 Enter。之後加入的人需要它；不能有空格，最多 128 字元。"},
    {"In your friend's game", "在朋友的房間裡"},
    {"Joining your friend's game", "正在加入朋友的房間"},
    {"Lists the games on this network and the public rooms on your relay, with a search. Pick one and its room or address is filled in below.", "列出本網路的房間和中轉上的公開房間，可搜尋；選中即填入下面。"},
    {"Room or address", "房間或位址"},
    {"The host's room name (found through your relay, Settings > Relay) or their IP address or PC name. A name without a dot is tried as a PC on your network first, then as a room. Copied an invite code or address? Press this: it is pasted.", "房主的房間名或 IP 位址、電腦名。不帶點的名字先按本網路的電腦來找。"},
    {"The host's join password: they see it on their Multiplayer page (Hosting, Join password).", "房主的加入密碼：房主在自己的連線頁能看到（房間已開，加入密碼）。"},
    {"Type the room name or address first.", "先輸入房間名或位址。"},
    {"List", "列表"},
    {"Online: the public rooms on your relay (Settings > Relay). This network: the games hosted in your home.", "線上：你的中轉上的公開房間（設定 > 中轉）。本網路：你家裡開的房間。"},
    {"Only the games whose name, or whose host's name, holds these letters.", "只顯示名稱或房主名字裡含有這些字的房間。"},
    {"Show", "顯示"},
    {"All games; only the ones you can join (your version, room for one more); or every game of your version.", "全部房間；只顯示你能加入的（同一版本，還有空位）；或同一版本的全部房間。"},
    {"Sort", "排序"},
    {"The most players first, the fewest first, or by name.", "人多的在前、人少的在前，或按名稱。"},
    {"Ask again", "重新取得"},
    {"Asks the relay for its public rooms again.", "重新向中轉取得公開房間。"},
    {"Forgets the games heard and listens again: the ones still hosting come back within 2 seconds.", "忘掉已發現的房間並重新監聽：仍在開的房間 2 秒內會回來。"},
    {"Fills in the Join page with this game: then Join (with its password, if it asks one).", "把這個房間填進加入頁：然後按加入（如果要密碼就輸入）。"},
    {"This game is full, or runs another version of co-op.", "這個房間滿了，或者用的是另一個連線版本。"},
    {"The relay that finds rooms by name and lists public rooms. Squadala's own is built in; type another (host or host:port) to use it instead. Cleared: Squadala's again. A change while you host applies at your next Host.", "按名稱找房間、列出公開房間的中轉。清空用套件內建的；也可填 主機 或 主機:連接埠。"},
    {"Your room's name on the relay when you host: 3 to 24 letters, digits, - or _. Friends type it to join. Empty: a join code instead. A change while you host applies at your next Host.", "開房時房間在中轉上的名稱：3 到 24 個字母、數字、- 或 _。留空則用邀請碼。"},
    {"When you host with a room name, the room shows on your relay's public list (Browse games), so players can pick it. Never your join password. Off: only players who know the name find it.", "開房時房間列進中轉的公開列表，玩家可選中加入；加入密碼絕不會公開。"},
    {"Joins your last friend's game again by itself: a few seconds after the game starts, and when the connection drops without you leaving. Off: you join again yourself.", "自動重進上次朋友的房間：啟動幾秒後、以及沒離開卻斷線時。關閉則手動。"},
    {"Damage taken", "受到傷害"},
    {"How much of an enemy's hit your own Link takes. Only yours: nobody else changes.", "你的林克受到敵人攻擊時承受多少。只影響你自己。"},
    {"Saves, New Game+, the original game, Auto-rejoin and Damage taken.", "存檔、New Game+、原版遊戲、自動重連和受到傷害。"},
    {"Password on this network", "本網路要密碼"},
    {"Not needed", "不需要"},
    {"Needed", "需要"},
    {"Not needed: when you host, players from a private address join without the join password. Only on a network you trust: a tunnel, a VPN or a port forward can bring others in that way.", "不需要：內網玩家不加密碼即可加入。只在你信任的網路用（VPN/連接埠轉發也算）。"},
    {"Original game", "原版遊戲"},
    {"From the next start, the game as it came: co-op, the pause menu's extra pages and buttons, Link's look, the co-op pack and code mods (Save Profiles) all off. Your saves are not touched. This switch stays in the F1 menu to turn it back.", "下次啟動起，連線與附加項全部關閉，遊戲回到原樣；存檔不受影響，F1 裡可改回。"},
    {"Relay: host or host:port (letters, digits, . and -; a port from 1 to 65535). It was not changed.", "中轉：主機或 主機:連接埠（字母、數字、. 和 -；連接埠 1 到 65535）。沒有改動。"},
    {"Room name: 3 to 24 letters, digits, - or _. It was not changed.", "房間名：3 到 24 個字母、數字、- 或 _。沒有改動。"},
    {"Nothing to paste: copy the room name or address first. You can also type it.", "沒有可貼上的：先複製房間名或位址。也可以直接輸入。"},
    {"The name the other players see over your Link and in the chat: 1 to 16 characters.", "其他玩家在你的林克頭上和聊天裡看到的名字：1 到 16 個字元。"},
    {"Start the game again to finish: {}", "重新啟動遊戲即可完成：{}"},
    {"it comes back as the original game.", "它會以原版遊戲回來。"},
    {"co-op and its extras come back.", "連線和附加功能會回來。"},
    {"Co-op, its menus, Link's look, the pack and mods are all off.", "連線、它的選單、林克的外觀、資源包和模組全部關閉。"},
    {"Co-op and its extras are on.", "連線和附加功能已開啟。"},
    {"Turn it off and start the game again to have co-op and the extras back.", "關掉它並重新啟動遊戲，連線和附加功能就會回來。"},
    {"Everything this kit adds stays off: the game plays as it came. Your saves are not touched.", "這個套件加的東西全部關閉：遊戲按原樣執行。你的存檔不受影響。"},
    {"It counts from the next start.", "從下次啟動起生效。"},
    {"Co-op stopped", "連線已停止"},
    {"You cannot join that game again.", "你不能再加入那個房間。"},
    {"Check the room and the join password, then Join again.", "檢查房間和加入密碼，然後重新加入。"},
    {"New join password: players who join from now on need it.", "新的加入密碼：之後加入的玩家需要它。"},
    {"The join password was not changed.", "加入密碼沒有改動。"},
    {"Not sent: co-op is not connected.", "沒有傳送：連線未連接。"},
    {"No game found on this network. Pick one in Browse games, or host one.", "本網路沒有找到房間。在「瀏覽房間」裡選一個，或者自己開房。"},
    {"Host or Join to play together again.", "開房或加入，就能再一起玩。"},
    {"VPN line", "VPN 那一行"},
    {"network line", "同一網路那一行"},
    {"Search: {}", "搜尋：{}"},
    {"Show: {}", "顯示：{}"},
    {"Sort: {}", "排序：{}"},
    {"Room or IP: {}", "房間或IP：{}"},
    {"To: {}", "目標：{}"},
    {"Again: kick {}", "再點：踢出 {}"},
    {"Again: ban {}", "再點：封禁 {}"},
    {"Join (port {})", "加入（連接埠 {}）"},
    {"Forward UDP {} to this PC", "把 UDP {} 轉發到這台電腦"},
    {"This network ({})", "本網路（{}）"},
    {"Turns {} away, as /deny in the chat does. They can ask again.", "拒絕 {}，和聊天裡的 /deny 一樣。對方可以再申請。"},
    {"{} asks to join your game. Lets them in, as /allow in the chat does.", "{} 申請加入你的遊戲。放行，和聊天裡的 /allow 一樣。"},
    {"{} asks to join your game.", "{} 申請加入你的遊戲。"},
    {"Turns {} away. They can ask again.", "拒絕 {}。對方可以再申請。"},
    {"{} asks for a password", "{} 需要密碼"},
    {"NG+ {}", "NG+ {}"},
    {"Could not write {}.", "寫不了 {}。"},
    {"Turned away: {}", "被拒：{}"},
    {"Your name is in use in that game: joined with{} after it.", "你的名字在那個房間裡已被使用：已在後面加上{}加入。"},
    {"Letting {} in.", "正在放行 {}。"},
    {"{} was turned away.", "已拒絕 {}。"},
    {"No {} yet", "還沒有 {}"},
    {"Copied the {}", "已複製 {}"},
    {"Joining {}...", "正在加入 {}…"},
    {"Pasted: {} characters.", "已貼上：{} 個字元。"},
    {"Letter: < {} >", "字母：< {} >"},
    {"No PC called {} was found. To join a room by its name, set a relay first: Co-op Settings, Relay. Or type the host's IP address.", "沒找到叫 {} 的電腦。按名加入需先設中轉（連線設定 > 中轉），或填房主 IP。"},
    {"Room {}: friends type it in Join a game (IP address), with your join password.", "房間 {}：朋友在「加入房間」（IP 位址）裡輸入它，再加上你的加入密碼。"},
    // (0.11.9, ui-tabs: the - menu tabs, Customize Eyes and Hair, the colour mixer)
    {"Eyes", "眼睛"},
    {"Hair", "頭髮"},
    {"The colour of the eyes, on your Link and seen by the other players.", "眼睛的顏色，在你的林克身上，其他玩家也看得到。"},
    {"The colour of the hair and the brows, on your Link and seen by the other players.", "頭髮和眉毛的顏色，在你的林克身上，其他玩家也看得到。"},
    {"Link", "林克"},
    {"Shields", "盾牌"},
    {"Swords", "劍"},
    {"Boots and gauntlets", "靴子與護手"},
    {"Cap Trim", "帽子飾邊"},
    {"Eye Colour", "眼睛顏色"},
    {"Hair Colour", "頭髮顏色"},
    // (npc-customize: a Character Select character's own Customize page)
    {"Character", "角色"},
    {"Clothing Colour", "衣服顏色"},
    {"Clothing Colour 2", "衣服顏色 2"},
    {"Clothing Colour 3", "衣服顏色 3"},
    {"Equipment", "裝備"},
    {"Shown", "顯示"},
    {"Left and Right change it.", "左右鍵切換。"},
    {"The colour of your character's hair and brows. The other players see it too.", "你的角色的頭髮和眉毛的顏色，其他玩家也看得到。"},
    {"The colour of your character's eyes. The other players see it too.", "你的角色的眼睛的顏色，其他玩家也看得到。"},
    {"A part of your character's clothes, in one of seven colours. The other players see it too.", "你的角色衣服的一部分，七種顏色之一，其他玩家也看得到。"},
    {"Your character's sword, shield and other gear shown or hidden.", "顯示或隱藏你的角色的劍、盾牌和其他裝備。"},
    {"Hylian Shield Frame", "海利亞之盾邊框"},
    {"Y: page", "Y：翻頁"},   // (Character Select's Customize screen's title, more than one page)
    {"A: Fine-tune", "A：調色"},
    {"Master Sword Hilt", "大師之劍劍柄"},
    {"Hue", "色相"},
    {"Saturation", "飽和度"},
    {"Brightness", "亮度"},
    {"Customize", "自訂"},
    {"This character has no colour options", "這個角色沒有顏色選項"},
    {"Link's colours are not on this page: press L until the Characters tab (the first tab of the - menu), pick Link, then Customize.", "林克的顏色不在這一頁：按L直到「角色」分頁（-選單的第一個分頁），選擇林克，然後選擇「自訂」。"},
    {"Characters tab", "角色分頁"},
    {"Left and Right try the colours; A picks any colour of your own.", "左右鍵試顏色；按A自己調任意顏色。"},
    {"Left and Right try the colours; Confirm picks any colour of your own. Your Link wears it when you close the menu. The other players see your gear in this colour, and your tunic in the nearest of the ten tunic colours.", "左右鍵試色；確認自定任意顏色，關選單即穿上。裝備用此色，衣服取最接近的十色之一。"},
    {"{} degrees", "{} 度"},
    {"Left and Right: round the colour wheel, {} degrees a press (red, yellow, green, cyan, blue, magenta, red).", "左右鍵：沿色輪轉動，每按一次 {} 度（紅、黃、綠、青、藍、洋紅、紅）。"},
    {"Left and Right: from grey (0%) to the full colour (100%), {}% a press.", "左右鍵：從灰色（0%）到全彩（100%），每按一次 {}%。"},
    {"Left and Right: from black (0%) to the brightest (100%), {}% a press.", "左右鍵：從黑色（0%）到最亮（100%），每按一次 {}%。"},
    {"{} (page {} of {})", "{}（第 {}/{} 頁）"},
    {"Your game", "你的房間"},
    {"Your game: {} asks", "你的房間：{} 申請加入"},
    {"Your game: {} ask", "你的房間：{} 人申請加入"},
    {"Find a game", "找房間"},
    {"Co-op failed: why", "連線失敗：原因"},
    {"Co-op settings", "連線設定"},
    {"Leave your game first", "先離開：加入"},
    {"Host settings", "房間設定"},
    {"{} (host)", "{}（房主）"},
    {"Graphics", "畫面"},
    {"Audio", "聲音"},
    {"Gameplay", "遊戲"},
    {"Controls", "操作"},
    {"Motion", "體感"},
    {"Debug", "偵錯"},
    // Difficulty in Co-op settings, /difficulty and the Commands page's new lines (row 226)
    {"Difficulty", "難度"},
    {"Automatic", "自動"},
    {"Enemy life", "敵人生命"},
    {"Enemy damage", "敵人傷害"},
    {"Enemies", "敵人數量"},
    {"Level", "難度等級"},
    {"Scale with players", "隨人數提升"},
    {"On: the level grows as more players join. Off: the level's own values, whoever joins or leaves.", "開：人越多，難度越高。關：固定為所選難度，不隨人數變化。"},
    {"Only the host can change it.", "只有房主能更改。"},
    {"For everyone in your game: enemies' life, the damage they deal and how many there are. Easy, Normal, Hard or Custom (your own values). Also /difficulty in the chat.", "對全房間生效：敵人生命、傷害和數量。簡單、普通、困難或自訂（自己設數值）。也可在聊天裡用 /difficulty。"},
    {"For the game you host: everyone plays with it from the start, and the game lists show it. Easy, Normal, Hard or Custom (your own values). Playing alone, enemies are as in the game.", "用於你開的房間：大家從一開始就按它玩，房間列表會顯示。簡單、普通、困難或自訂（自己設數值）。單人遊玩時敵人和原版一樣。"},
    {"How much life enemies have: 25% to 500% of the game's, in steps of 25.", "敵人的生命：遊戲原本的 25% 到 500%，每次 25。"},
    {"How much damage enemies deal to players: 25% to 400% of the game's, in steps of 25.", "敵人對玩家造成的傷害：遊戲原本的 25% 到 400%，每次 25。"},
    {"Boss life", "BOSS 生命"},
    {"Boss damage", "BOSS 傷害"},
    {"How much life bosses have: 25% to 500%. It follows Enemy life while the two are the same.", "BOSS 的生命：25% 到 500%。和敵人生命相同時會跟著它變。"},
    {"How much damage bosses deal: 25% to 400%. It follows Enemy damage while the two are the same.", "BOSS 造成的傷害：25% 到 400%。和敵人傷害相同時會跟著它變。"},
    {"In force: enemies", "當前：敵人"},
    {"In force: bosses", "當前：BOSS"},
    {"Enemy life / damage now.", "當前敵人的生命 / 傷害。"},
    {"Boss life / damage now. A boss fight keeps the values it had at the boss's first hit.", "當前 BOSS 的生命 / 傷害。BOSS 戰沿用第一次打中 BOSS 時的數值。"},
    {"Custom values", "自訂數值"},
    {"Your own values: enemy life, damage and number, and boss life and damage.", "自己設數值：敵人的生命、傷害和數量，以及 BOSS 的生命和傷害。"},
    {"How many enemies: 100% is the game's, 200% one more beside each, up to 300%, in steps of 25.", "敵人數量：100% 是遊戲原本的，200% 每個旁邊多一個，最多 300%，每次 25。"},
    {"This game's server does not say a difficulty: enemies as in the game.", "這個房間的伺服器沒有給出難度：敵人和原版一樣。"},
    {"Only the host can change the difficulty, while hosting.", "只有正在開房的房主能更改難度。"},
    {"Says the down-but-not-out rules in this game: on or off, the bleed-out time, the revive hold and the hearts a revived player gets.", "顯示這個房間的倒地規則：開或關、倒地等待時間、救起要按住多久、被救起的玩家得到幾顆心。"},
    {"The host only: on, a player out of hearts goes down and another player can revive them; off, the game's own death. For everyone.", "僅房主：開啟則沒心的玩家倒地可被救起；關閉按原版死亡。對所有人。"},
    {"The host only: how long a downed player waits for a revive, 10 to 240 seconds.", "僅房主：倒地的玩家等待救起的時間，10 到 240 秒。"},
    {"The host only: how long A is held to revive, 0.5 to 10 seconds (halves allowed).", "僅房主：救起時要按住 A 多久，0.5 到 10 秒（可以用半秒）。"},
    {"The host only: the hearts a revived player gets (halves allowed).", "僅房主：被救起的玩家得到幾顆心（可以用半顆）。"},
    {"Says the difficulty in this game: enemies' life, the damage they deal and how many there are.", "顯示這個房間的難度：敵人的生命、造成的傷害和數量。"},
    {"The host only: easy, normal or hard, for everyone; /difficulty scale on or off: whether it grows with the players. The same as Difficulty in Co-op settings while you host.", "僅房主：easy、normal、hard，對所有人生效；/difficulty scale on 或 off：是否隨人數變難。"},
    {"The host only: your own values in percent: life 25 to 500, damage 25 to 400, enemies 100 to 300, in steps of 25.", "僅房主：你自己的百分比數值：生命 25 到 500，傷害 25 到 400，敵人數量 100 到 300，每次 25。"},
    {"difficulty: the server has not said it yet", "難度：伺服器還沒有給出"},
    {"difficulty: only the host can change it", "難度：只有房主能更改"},
    {"difficulty: /difficulty auto, easy, normal or hard, /difficulty scale on or off, or /difficulty custom <life> <damage> <enemies> (life 25-500, damage 25-400, enemies 100-300, steps of 25)", "難度：/difficulty auto、easy、normal 或 hard，/difficulty scale on 或 off，或 /difficulty custom <生命> <傷害> <敵人數量>（生命 25-500，傷害 25-400，敵人數量 100-300，每次 25）"},
    // The help of every co-op row the - page shows (help-lines, 0.11.10)
    {"Co-op's own menu: what co-op is doing now, with Host, Join, Stop and Leave.",
     "連線自己的選單：目前狀態，以及建立、加入、停止、離開。"},
    {"Copies your game's room name or code. Send it to your friends so they can join.",
     "複製你房間的名稱或邀請碼，傳給朋友就能加入。"},
    {"Lets in the first player who asks to join your game.",
     "讓第一個請求加入的玩家進入你的房間。"},
    {"Starts hosting a game on this PC now. Your friends play on your save.",
     "現在在這台電腦上開房。朋友使用你的存檔遊玩。"},
    {"Leaves the game, or stops hosting yours. Press A again to confirm.",
     "離開房間，或停止你的房間。再按一次 A 確認。"},
    {"Pastes the answer code a friend sent you back, so they can come in.",
     "貼上朋友傳回的應答碼，讓他進入。"},
    {"Copies this game's answer code. Send it to the host so they can let you in.",
     "複製本遊戲的應答碼，傳給房主讓他放你進去。"},
    {"Everyone in the game. Pick a player to see what you can do.",
     "房間裡的所有人。選一名玩家查看可用操作。"},
    {"Players who ask to join your game: let them in or refuse them.",
     "請求加入你房間的玩家：放行或拒絕。"},
    {"Join a friend's game: with a code they sent you, or the last game again.",
     "加入朋友的房間：使用他傳來的邀請碼，或再次加入上一個房間。"},
    {"Back to the rows before. B does the same.",
     "返回上一層。按 B 效果相同。"},
    {"Refuses the first player who asks to join your game.",
     "拒絕第一個請求加入的玩家。"},
    {"Joins with the code you copied. You play on the host's save; yours are not touched.",
     "使用你複製的邀請碼加入。你在房主的存檔上遊玩，自己的存檔不動。"},
    {"Joins the last game you played in again.",
     "再次加入你上次玩的房間。"},
    {"Your game now: what co-op is doing, the lines to give your friends, and why it stopped.",
     "你目前的房間：連線狀態、給朋友的連線資訊，以及停止的原因。"},
    {"Copies your address on this network. Friends paste it in Join a game's Room row.",
     "複製同一網路的朋友用來加入你的連線資訊。"},
    {"Copies your address on your VPN. Friends paste it in Join a game's Room row.",
     "複製 VPN 裡的朋友用來加入你的連線資訊。"},
    {"Loads the host's save again, so your game matches theirs.",
     "重新載入房主的存檔，讓你的遊戲和他的一致。"},
    {"This player: go to them, or mute their voice or chat for you.",
     "這名玩家：傳送到他身邊，或為你自己靜音他的語音或聊天。"},
    {"The next page of players.",
     "下一頁玩家。"},
    {"The host's controls for this player: mute them for everyone, kick or ban.",
     "房主對這名玩家的操作：為所有人靜音、踢出或封鎖。"},
    {"Takes you to this player.",
     "傳送到這名玩家身邊。"},
    {"Mutes this player's voice for you only, or lets you hear it again.",
     "只為你靜音這名玩家的語音，或重新聽到。"},
    {"Hides this player's chat for you only, or shows it again.",
     "只為你隱藏這名玩家的聊天，或重新顯示。"},
    {"Mutes this player's voice for everyone, or unmutes it.",
     "為所有人靜音這名玩家的語音，或取消靜音。"},
    {"Mutes this player's chat for everyone, or unmutes it.",
     "為所有人屏蔽這名玩家的聊天，或取消屏蔽。"},
    {"Sends this player out of your game. Press A again to confirm.",
     "把這名玩家踢出你的房間。再按一次 A 確認。"},
    {"Keeps this player out until you stop hosting. Press A again to confirm.",
     "在你停止房間之前不讓這名玩家進入。再按一次 A 確認。"},
    {"Type the room name your friend gave you, or their address (192.168.1.5:27510).",
     "輸入朋友給你的房間名稱。"},
    {"Type the game's join password, if it has one.",
     "輸入房間的加入密碼（如果有）。"},
    {"Joins that room with the password typed.",
     "使用輸入的密碼加入該房間。"},
    {"Games on your network that you can join.",
     "你網路裡可以加入的房間。"},
    {"This game: type its join password if it has one, then join.",
     "這個房間：有密碼就先輸入，然後加入。"},
    {"Joins this game with the password typed.",
     "使用輸入的密碼加入這個房間。"},
    {"The next page of games.",
     "下一頁房間。"},
    {"When on, co-op joins the game again by itself if the connection drops.",
     "開啟後，連線中斷時連線會自動重新加入房間。"},
    {"Shows your game's join password, or hides it again.",
     "顯示你房間的加入密碼，或重新隱藏。"},
    {"Your game's join password: show it, or change it.",
     "你房間的加入密碼：顯示或更改。"},
    {"Type a new join password. Players who join from now on need it.",
     "輸入新的加入密碼。之後加入的玩家需要它。"},
    {"Type the port your game uses when you host. Hosting starts again on it.",
     "輸入你開房時使用的連接埠。房間會在該連接埠重新開啟。"},
    {"Type the relay's address to see its public rooms. It is saved.",
     "輸入中繼的位址以查看它的公開房間。會被儲存。"},
    {"Type words to find rooms with them in their names.",
     "輸入文字，尋找名稱中含有它的房間。"},
    {"Lists the games on your network.",
     "列出你網路裡的房間。"},
    {"Lists the public rooms online.",
     "列出線上的公開房間。"},
    {"Looks for games again.",
     "重新尋找房間。"},
    {"When on, your game's room is listed online while you host, so anyone can find it.",
     "開啟後，你開房時房間會列在網路上，任何人都能找到。"},
    {"Switches between the public rooms online and the games on your network.",
     "在線上公開房間和本網路房間之間切換。"},
    {"Which games the list shows: all, open ones, or this version only.",
     "列表顯示哪些房間：全部、開放的，或僅此版本。"},
    {"The list's order: most players, fewest players, or by name.",
     "列表的順序：人數最多、人數最少，或按名稱。"},
    {"Type the room name your game has when you host. It is saved.",
     "輸入你開房時的房間名稱。會被儲存。"},
    {"Customize Link, co-op settings, the chat's commands and local co-op.",
     "林克外觀、連線設定、聊天指令和本機雙人。"},
    {"This page's rows are on the list. Right or A to pick one.",
     "這一頁的選項在右邊的列表裡。按右或 A 選擇。"},
    {"Host a game: start it, then give your friends its code and let them in.",
     "建立房間：開房後把邀請碼給朋友，再放他們進來。"},
    {"Co-op settings at the host rows: game, approving joins, PvP and Down but not out.",
     "連線設定裡的房主選項：遊戲、審批加入、PvP 和倒地不死。"},
    {"A game you can join: A opens it, with a row for its join password if it has one.",
     "可以加入的房間：按 A 開啟，有密碼的會有一行輸入密碼。"},
    {"Left and Right pick a letter, A types it. Delete, OK and Cancel are below. A keyboard types too.",
     "左右選字母，A 輸入。下方有刪除、確定和取消。鍵盤也能輸入。"},
    // (the port's state on the details list, the "(you)" after the own name,
    // the turned-away line's endings: pieces of lines the module composes)
    {"open", "開放"},
    {"shut", "未開放"},
    {" Leave.", " 請先離開。"},
    {" Leave, then join again.", " 請先離開，稍後再加入。"},
    {"{}  < {} of {} >", "{}  < {}/{} >"},

};

std::string Trim(std::string s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) {
        s.erase(s.begin());
    }
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
        s.pop_back();
    }
    return s;
}

// The game's folder: the exe's, or the one above it when the exe is in a
// "bin" folder beside image.bin (Longshot's game_module_path, vk_paths.h).
// Longshot v3 keeps language.txt and longshot_options.ini there; v4 has
// neither (its settings are the game's: CoopGameSetting, read first).
std::string GameFolder() {
#ifdef _WIN32
    char exe[MAX_PATH] = {};
    const DWORD n = GetModuleFileNameA(nullptr, exe, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        return {};
    }
    std::string dir(exe, n);
    const std::size_t cut = dir.find_last_of("\\/");
    if (cut == std::string::npos) {
        return {};
    }
    dir.resize(cut);
    const std::size_t up = dir.find_last_of("\\/");
    if (up != std::string::npos && dir.size() - up - 1 == 3 && _strnicmp(dir.c_str() + up + 1, "bin", 3) == 0 &&
        GetFileAttributesA((dir.substr(0, up) + "\\image.bin").c_str()) != INVALID_FILE_ATTRIBUTES) {
        dir.resize(up);
    }
    return dir;
#else
    return {};
#endif
}

// The game's language, which the Menu language row's Auto follows: HOS_LANGUAGE
// when the game was started with it, else on v4 the game's game_language line
// (a language code: longshot-game settings_now.rs line(), row_code; none when
// the player chose none), else (v3) language.txt's first line that is
// not a comment (a UTF-8 mark at its start skipped), else English: the game
// and Longshot's Auto run in en-US then and never ask the system, so the tabs
// match them (longshot-src host/nn_applet.c, gpu/vk/vk_menu_i18n.h
// game_language()). Read once: the game reads it at its start too, and Auto
// keeps that one until a restart.
std::string ReadLanguage() {
    if (const char* env = std::getenv("HOS_LANGUAGE"); env != nullptr && *env != '\0') {
        return Trim(env);
    }
    if (const auto v4 = CoopGameSetting::Line("game_language"); v4 && !Trim(*v4).empty()) {
        return Trim(*v4);
    }
    const std::string folder = GameFolder();
    if (!folder.empty()) {
        std::ifstream file(folder + "\\language.txt");
        std::string line;
        bool first = true;
        while (std::getline(file, line)) {
            if (first && line.rfind("\xEF\xBB\xBF", 0) == 0) {
                line.erase(0, 3);
            }
            first = false;
            const std::string text = Trim(line);
            if (!text.empty() && text.front() != '#') {
                return text;
            }
        }
    }
    return "en";
}

// The Menu language row: on v4 the game's menu_language line, asked at each
// look (the run's value, never settings.toml: design-longshot4-install A3
// (4)); on v3 longshot_options.ini as it was last read: Longshot's menu writes it on
// every change of a row, so a change of Menu language shows here within a
// moment (its write time is looked at a few times a second, the file read
// only when that changed).
struct MenuIni {
    std::mutex mutex;
    std::chrono::steady_clock::time_point checked{};
    std::filesystem::file_time_type written{};
    bool seen = false;
    int value = 0;   // (menu_language=: 0 Auto)
};

int MenuLanguageNow() {
    static MenuIni ini;
    std::lock_guard lock(ini.mutex);
    const auto now = std::chrono::steady_clock::now();
    if (ini.seen && now - ini.checked < std::chrono::milliseconds(250)) {
        return ini.value;
    }
    ini.checked = now;
    ini.seen = true;
    if (const auto line = CoopGameSetting::Fn()) {
        const auto text = CoopGameSetting::LineWith(line, "menu_language");
        if (!text) {
            return ini.value = 0;   // (no line: Auto, the game's default)
        }
        return ini.value = MenuLanguageAfterRead(ini.value, "menu_language=" + *text + "\n", nullptr);
    }
    const std::string folder = GameFolder();
    if (folder.empty()) {
        return ini.value = 0;
    }
    // (the ANSI path GetModuleFileNameA gave, as language.txt's)
    const std::filesystem::path path(folder + "\\longshot_options.ini");
    std::error_code error;
    const auto written = std::filesystem::last_write_time(path, error);
    if (error) {
        return ini.value;   // (no options file yet: Auto; or it is being replaced: the last value)
    }
    if (written == ini.written) {
        return ini.value;
    }
    std::ifstream file(path, std::ios::binary);
    std::ostringstream text;
    text << file.rdbuf();
    bool good = false;
    ini.value = MenuLanguageAfterRead(ini.value, text.str(), &good);
    if (good) {
        ini.written = written;   // (else read again at the next look: Longshot was writing it)
    }
    return ini.value;
}

bool SameCode(std::string_view a, std::string_view b) {   // (pt-br is pt-BR, as Longshot's same_code)
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

const Entry* Find(const Lang& lang, std::string_view en) {
    for (int i = 0; i < lang.count; ++i) {
        if (en == lang.entries[i].en) {
            return &lang.entries[i];
        }
    }
    return nullptr;
}

// The text of `entry` with every "{}" filled by `middle` (left to right: the
// same middle when there is more than one).
std::string Fill(const char* text, std::string_view middle) {
    std::string out;
    const std::string_view t(text);
    for (std::size_t i = 0; i < t.size();) {
        if (t[i] == '{' && i + 1 < t.size() && t[i + 1] == '}') {
            out += middle;
            i += 2;
        } else {
            out += t[i];
            ++i;
        }
    }
    return out;
}

}  // namespace


// ---------------------------------------------------------------------------
// The place names. They are not the tab's words but the game's own:
// places.json, which the puppet pack writes from the player's files
// (lichii/hook/coop_hud_places.h), names a scene ("Hyrule Field") and the HUD
// and the lobby draw that name. So they are a table of their own, apart from
// the tab's lines: a name the table does not have stays as the game wrote it,
// and the lines above are still checked to be lines of the module's source,
// which a place name is not.

struct PlaceName {
    const char* en;
    const char* hans;
    const char* hant;
};

constexpr PlaceName kPlaces[] = {
    {"Bottom of the Well", "井底", "井底"},
    {"Death Mountain Crater", "死亡火山口", "死亡火山口"},
    {"Death Mountain Trail", "死亡山道", "死亡山道"},
    {"Dodongo Cavern", "多多哥洞窟", "多多哥洞窟"},
    {"Evil Desert Colossus", "邪恶沙漠巨像", "邪惡沙漠巨像"},
    {"Fire Temple", "火之神殿", "火之神殿"},
    {"Forest Temple", "森之神殿", "森之神殿"},
    {"Ganondorf's Castle", "加农多夫城堡", "加農多夫城堡"},
    {"Gerudo Fortress", "格鲁德要塞", "格魯德要塞"},
    {"Gerudo Proving Grounds", "格鲁德试炼场", "格魯德試煉場"},
    {"Gerudo Valley", "格鲁德峡谷", "格魯德峽谷"},
    {"Goron City", "哥隆城", "哥隆城"},
    {"Graveyard", "墓地", "墓地"},
    {"Great Deku Tree", "德库大树", "德庫大樹"},
    {"Hall of Fallen Foes", "阵亡敌人之间", "陣亡敵人之間"},
    {"Hyrule Castle", "海拉鲁城堡", "海拉魯城堡"},
    {"Hyrule Castle Town", "海拉鲁城下町", "海拉魯城下町"},
    {"Hyrule Field", "海拉鲁平原", "海拉魯平原"},
    {"Ice Cavern", "冰之洞窟", "冰之洞窟"},
    {"Ingo Ranch", "英戈牧场", "英戈牧場"},
    {"Inside Ganondorf's Castle", "加农多夫城堡内部", "加農多夫城堡內部"},
    {"Kakariko Village", "卡卡利科村", "卡卡利科村"},
    {"Kokiri Forest", "科吉里森林", "科吉里森林"},
    {"Lake Hylia", "海利亚湖", "海利亞湖"},
    {"Lon Lon Ranch", "隆隆牧场", "隆隆牧場"},
    {"Lord Jabu-Jabu's Belly", "加布加布大人腹中", "加布加布大人腹中"},
    {"Lost Woods", "迷途森林", "迷途森林"},
    {"Mirage Desert", "蜃景沙漠", "蜃景沙漠"},
    {"Sacred Grove", "圣地之林", "聖地之林"},
    {"Shadow Temple", "暗之神殿", "暗之神殿"},
    {"Spirit Temple", "魂之神殿", "魂之神殿"},
    {"Temple of Time", "时之神殿", "時之神殿"},
    {"Water Temple", "水之神殿", "水之神殿"},
    {"Zora Domain", "佐拉领地", "佐拉領地"},
    {"Zora Fountain", "佐拉泉", "佐拉泉"},
    {"Zora River", "佐拉河", "佐拉河"},
};

const Lang kLangs[] = {
    {"en", "English", nullptr, 0},
    {"zh-Hans", "简体中文", kzh_Hans, int(sizeof kzh_Hans / sizeof kzh_Hans[0])},
    {"zh-Hant", "繁體中文", kzh_Hant, int(sizeof kzh_Hant / sizeof kzh_Hant[0])},
};
const int kLangCount = int(sizeof kLangs / sizeof kLangs[0]);

const Lang* ForCode(std::string_view code) {
    // The code itself, else its first part (zh-Hans-CN: zh-Hans; as the
    // menu's Auto does it), any case. English and unknown codes: nullptr.
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < kLangCount; ++i) {
            const std::string_view entry = kLangs[i].code;
            if (SameCode(code, entry) ||
                (pass == 1 && code.size() > entry.size() && code[entry.size()] == '-' &&
                 SameCode(code.substr(0, entry.size()), entry))) {
                return kLangs[i].entries != nullptr ? &kLangs[i] : nullptr;
            }
        }
    }
    // Chinese named by its region, with no script in the code ("zh-CN",
    // "zh-TW", "zh-HK", as a language.txt may have it): the script
    // is what the tables are apart by, so the regions stand for them here.
    // Simplified: the mainland, Singapore and Malaysia; traditional: Taiwan,
    // Hong Kong and Macau. Any other "zh-..." is taken as Simplified; other
    // languages' regions ("en-US", "pt-BR", "es-419") are not Chinese.
    if (code.size() > 3 && code[2] == '-' && SameCode(code.substr(0, 2), "zh")) {
        const std::string_view region = code.substr(3);
        const bool traditional = SameCode(region, "TW") || SameCode(region, "HK") || SameCode(region, "MO") ||
                                 SameCode(region, "Hant");
        return ForCode(traditional ? "zh-Hant" : "zh-Hans");
    }
    return nullptr;
}

int MenuLanguageSetting(std::string_view ini) {
    int value = -1;
    std::size_t at = 0;
    while (at < ini.size()) {
        std::size_t end = ini.find('\n', at);
        if (end == std::string_view::npos) {
            break;   // (a last line with no line end: cut while Longshot writes it, "menu_language=1" of 13)
        }
        std::string_view line = ini.substr(at, end - at);
        at = end + 1;
        constexpr std::string_view kKey = "menu_language=";
        if (line.substr(0, kKey.size()) != kKey) {
            continue;
        }
        line.remove_prefix(kKey.size());
        int n = 0;
        std::size_t digits = 0;
        while (digits < line.size() && digits < 4 && std::isdigit(static_cast<unsigned char>(line[digits]))) {
            n = n * 10 + (line[digits] - '0');
            ++digits;
        }
        value = digits > 0 ? n : -1;   // (the last line wins, as Longshot's own reader)
    }
    return value;
}

int MenuLanguageAfterRead(int last, std::string_view ini, bool* good) {
    // Longshot writes the whole file again on each change (fopen "w"): read
    // in between, it is empty or cut short. Such a read keeps the last value.
    const int value = MenuLanguageSetting(ini);
    if (good != nullptr) {
        *good = value >= 0;
    }
    return value >= 0 ? value : last;
}

const char* MenuLanguageCode(int setting) {
    // Longshot's menu_i18n.h kLangs in order (rc.3 0c74253d, same on rc.4 53f96d78; check again at
    // each re-pin): the Menu language row is 0 Auto, then kLangs[setting - 1].
    static constexpr const char* kMenuLangs[] = {"en", "pt-BR", "es-419", "es", "fr", "de", "it",
                                                 "nl", "pl",    "ru",     "ja", "ko", "zh-Hans", "zh-Hant"};
    constexpr int kCount = int(sizeof kMenuLangs / sizeof kMenuLangs[0]);
    if (setting <= 0) {
        return nullptr;   // (Auto: the game's language)
    }
    return setting <= kCount ? kMenuLangs[setting - 1] : "en";   // (a newer Longshot's language: none of ours)
}

namespace {
std::atomic<bool> g_forced_on{false};
std::atomic<const Lang*> g_forced{nullptr};
}  // namespace

void ForceLanguage(const char* code) {
    if (code == nullptr) {
        g_forced_on = false;
        return;
    }
    g_forced = ForCode(code);
    g_forced_on = true;
}

const std::string& GameLanguage() {
    static const std::string code = ReadLanguage();   // (read once: the game picks its language at its start)
    return code;
}

const Lang* Current() {
    if (g_forced_on) {
        return g_forced;
    }
    // Longshot's Menu language row picks the table, but our tabs are the game's own panes now (0.11.9 on), drawn with
    // the font set the game loaded for ITS language, not Longshot's ImGui fonts: a table that set has no letters for
    // shows English (row 139, ui-fit-139-2: menu_language 13 on an English game drew boxes).
    const std::string& game_code = GameLanguage();   // (read once: the game picks its font set at its start)
    if (const char* menu = MenuLanguageCode(MenuLanguageNow())) {
        return Shown(ForCode(menu), game_code);
    }
    static const Lang* const game = Shown(ForCode(game_code), game_code);   // (Auto)
    return game;
}

FontSet FontSetFor(std::string_view game_code) {
    const auto starts = [&](std::string_view code) {
        return game_code.size() >= code.size() && SameCode(game_code.substr(0, code.size()), code) &&
               (game_code.size() == code.size() || game_code[code.size()] == '-' || game_code[code.size()] == '_');
    };
    if (starts("ko")) return FontSet::kKRko;
    if (starts("ru")) return FontSet::kEUru;
    if (starts("zh")) {
        const Lang* t = ForCode(game_code);
        return t != nullptr && std::string_view(t->code) == "zh-Hant" ? FontSet::kTWzh : FontSet::kCNzh;
    }
    return FontSet::kBase;
}

const Lang* Shown(const Lang* menu, std::string_view game_code) {
    if (menu == nullptr) return nullptr;
    // (the set a table's letters need: our tables are the two Chinese ones; a new table names its set here)
    const std::string_view code = menu->code;
    const FontSet needs = code == "zh-Hant" ? FontSet::kTWzh : code == "zh-Hans" ? FontSet::kCNzh : FontSet::kBase;
    return FontSetFor(game_code) == needs ? menu : nullptr;
}

namespace {

// A line the tab builds around a number, a name or a code: the fixed ends,
// what the table's line for it looks like, and whether the middle is itself a
// word of the table ("invite code", "hosting").
struct Shape {
    const char* before;   // the fixed start, as the tab writes it
    const char* after;    // the fixed end
    const char* key;      // the table's line, with {} where the middle goes
    bool words;           // the middle is a word the table has too
};

// Longest ends first: "Loading X's save..." must not be taken for "Getting".
constexpr Shape kShapes[] = {
    {"Friends on your ", " paste this line in Join (address and password):",
     "Friends on your {} paste this line in Join (address and password):", true},
    {"Friends on your ", " paste this line in Join (no password needed):",
     "Friends on your {} paste this line in Join (no password needed):", true},
    {"Press ", " in the game to open the chat box; Enter sends, Esc closes. A line that starts with / is a command, "
               "not chat. To use another key: Settings, Chat key.",
     "Press {} in the game to open the chat box; Enter sends, Esc closes. A line that starts with / is a command, "
     "not chat. To use another key: Settings, Chat key.", false},
    {"Co-op is on: ", " players", "Co-op is on: {} players", false},
    // (another player's character not downloaded: "Player 3 plays ...", coop_char_slots.h)
    {"", " plays a character you have not downloaded, shown as Link (press N at the kit's start to get Snail's NPC characters).",
     "{} plays a character you have not downloaded, shown as Link (press N at the kit's start to get Snail's NPC characters).", false},
    // (the caller writes "Player N": the number in the table's own "玩家 N", as every other Player line)
    {"Player ", " plays a character you have not downloaded, shown as Link (press N at the kit's start to get Snail's NPC characters).",
     "Player {} plays a character you have not downloaded, shown as Link (press N at the kit's start to get Snail's NPC characters).", false},
    {"Hosting: ", " players", "Hosting: {} players", false},
    {"Join ", " again", "Join {} again", false},
    {"No ", " yet.", "No {} yet.", true},
    {"Copied: ", "", "Copied: {}", false},
    {"", " friend(s) joined.", "{} friend(s) joined.", false},
    // The boss room's chat notices (lichii/hook/coop_boss.cpp, #50): "<name> took the blue warp". Before
    // the shapes with an empty end below ("Player {}"), which a name could also fit.
    {"", " took the blue warp", "{} took the blue warp", false},
    {"", " left the boss room", "{} left the boss room", false},
    // design-form-unlock-banner (lichii/hook/coop_form_unlock_notice.h): "<the game's name of the enemy> form
    // unlocked! ..." on the game's banner, the name put in by TrAround. Before " left" (a longer end first).
    {"", " form unlocked! Hold the left stick down to swap.", "{} form unlocked! Hold the left stick down to swap.", false},
    {"", " form unlocked! Child Link can swap to it.", "{} form unlocked! Child Link can swap to it.", false},
    // The chat's join and leave notices (lichii/hook/coop_hook.cpp): "<name> joined" / "<name> left".
    // They had no shape, so the whole line missed the table and stayed English ("Saria left").
    // After " left the boss room": longest end first.
    {"", " joined", "{} joined", false},
    {"", " left", "{} left", false},
    // The chat's own notices with a number or a note (lichii/hook/coop_hook.cpp:
    // "joined as player 2", "server <refusal>"). They are counted lines, not
    // names, so they come after the name forms.
    {"joined as player ", "", "joined as player {}", false},
    {"reconnected as player ", "", "reconnected as player {}", false},
    // The note after "server " is the refusal line (it starts "refused: "), and
    // that has its own shape: the middle here is not a word of the table.
    {"server ", "", "server {}", false},
    {"Getting ", "'s save...", "Getting {}'s save...", false},
    {"Loading ", "'s save...", "Loading {}'s save...", false},
    {"Multiplayer: ", "", "Multiplayer: {}", true},
    // The host's save at the title (the AutoLoad lines of before 0.11; SaveWait::Line in coop_title_menu.h now).
    {"", "'s save is not here yet (it still loads by itself if it comes): Continue plays your own save, New Game "
         "starts a new one.",
     "{}'s save is not here yet (it still loads by itself if it comes): Continue plays your own save, New Game "
     "starts a new one.", false},
    {"", "'s game ended before the save came: Continue plays your own save, New Game starts a new one.",
     "{}'s game ended before the save came: Continue plays your own save, New Game starts a new one.", false},
    {"Getting ", "'s save: it loads by itself when it is here...",
     "Getting {}'s save: it loads by itself when it is here...", false},
    // (branch join-continue's lines, 0.11)
    {"", "'s save is not here yet (the chat says Success when it is): Continue plays your own save, New Game "
         "starts a new one.",
     "{}'s save is not here yet (the chat says Success when it is): Continue plays your own save, New Game "
     "starts a new one.", false},
    {"Getting ", "'s save: don't load a save yet...", "Getting {}'s save: don't load a save yet...", false},
    {"", "'s save is in: load any save.", "{}'s save is in: load any save.", false},
    {"", " has no save yet: New Game starts one, Continue plays your own.",
     "{} has no save yet: New Game starts one, Continue plays your own.", false},
    {"Press Continue to play ", "'s save.", "Press Continue to play {}'s save.", false},
    {"Host: ", " (you)",
     "Host: {} (you)", false},
    {"Host: ", "",
     "Host: {}", false},
    {"Player ", " (you)",
     "Player {} (you)", false},
    {"", " (you)",
     "{} (you)", false},
    {"Players  ", "",
     "Players  {}", false},
    {"Room  ", "",
     "Room  {}", false},
    {"", " hearts",
     "{} hearts", false},
    {"", " ms",
     "{} ms", false},
    {"", " hearts",
     "{} / {} hearts", false},
    {"", " more players can join",
     "{} more players can join", false},
    {"", " more player can join",
     "{} more player can join", false},
    {"The host muted their ", " for everyone.",
     "The host muted their {} for everyone.", true},
    {"Teleporting to ", ": the chat says how it goes.",
     "Teleporting to {}: the chat says how it goes.", false},
    {"Kicking ", ".",
     "Kicking {}.", false},
    {"Banning ", ".",
     "Banning {}.", false},
    {"Player ", ". Press to see what you can do.",
     "Player {}. Press to see what you can do.", false},
    {"Player ", ". Press to see yourself.",
     "Player {}. Press to see yourself.", false},
    {"Restart needed: ", "",
     "Restart needed: {}", false},
    {"No mods in ", ". Put each mod in its own folder there.",
     "No mods in {}. Put each mod in its own folder there.", false},
    {"Randomizer: ", "",
     "Randomizer: {}", false},
    {"Co-op: ", "",
     "Co-op: {}", false},
    {"Player ", "",
     "Player {}", false},
    {"Room: ", "", "Room: {}", false},
    {"Copy room: ", "", "Copy room: {}", false},
    {"Players (", ")", "Players ({})", false},
    {"Let in ", "", "Let in {}", false},
    {"Teleport to ", "", "Teleport to {}", false},
    {"Kick ", "", "Kick {}", false},
    {"A again: kick ", "", "A again: kick {}", false},
    {"A again: ban ", "", "A again: ban {}", false},
    {"Refuse ", "", "Refuse {}", false},
    {"+", " more ask", "+{} more ask", false},
    {"Join ", "", "Join {}", false},
    {"Joined ", "", "Joined {}", false},
    {"With ", "", "With {}", false},
    {"Password: ", "", "Password: {}", false},
    {"teleport: ", " is busy (loading, a cutscene, a talk or in the air); try again soon", "teleport: {} is busy (loading, a cutscene, a talk or in the air); try again soon", false},
    {"teleport: ", " said no", "teleport: {} said no", false},
    {"teleport: ", " is in a boss fight; no teleport there", "teleport: {} is in a boss fight; no teleport there", false},
    {"teleport: ", " is not in the game", "teleport: {} is not in the game", false},
    {"With ", " players", "With {} players", false},
    {"With ", " player", "With {} player", false},
    {"Co-op: ", " player", "Co-op: {} player", false},
    {"Co-op: ", " players", "Co-op: {} players", false},
    // (0.11.8's screens, PR #308)
    {"Hosting: ", "", "Hosting: {}", true},   // ("Hosting: just you"; "Hosting: 3 players" is the shape above)
    {"Start the game again to finish: ", "", "Start the game again to finish: {}", true},
    {"No PC called ", " was found. To join a room by its name, set a relay first: Co-op Settings, Relay. Or type the host's IP address.",
     "No PC called {} was found. To join a room by its name, set a relay first: Co-op Settings, Relay. Or type the host's IP address.", false},
    {"Room ", ": friends type it in Join a game (IP address), with your join password.",
     "Room {}: friends type it in Join a game (IP address), with your join password.", false},
    {"Turns ", " away, as /deny in the chat does. They can ask again.",
     "Turns {} away, as /deny in the chat does. They can ask again.", false},
    {"Turns ", " away. They can ask again.", "Turns {} away. They can ask again.", false},
    {"", " asks to join your game. Lets them in, as /allow in the chat does.",
     "{} asks to join your game. Lets them in, as /allow in the chat does.", false},
    {"", " asks to join your game.", "{} asks to join your game.", false},
    {"", " asks for a password", "{} asks for a password", false},
    {"Your name is in use in that game: joined with", " after it.",
     "Your name is in use in that game: joined with{} after it.", false},
    {"Forward UDP ", " to this PC",
     "Forward UDP {} to this PC", false},
    {"Room or IP: ", "",
     "Room or IP: {}", false},
    {"Again: kick ", "",
     "Again: kick {}", false},
    {"Again: ban ", "",
     "Again: ban {}", false},
    {"Join (port ", ")",
     "Join (port {})", false},
    {"Pasted: ", " characters.",
     "Pasted: {} characters.", false},
    {"Letter: < ", " >",
     "Letter: < {} >", true},
    {"Could not write ", ".",
     "Could not write {}.", false},
    {"Search: ", "",
     "Search: {}", false},
    {"Show: ", "",
     "Show: {}", true},
    {"Sort: ", "",
     "Sort: {}", true},
    {"Turned away: ", "",
     "Turned away: {}", true},
    {"Letting ", " in.",
     "Letting {} in.", false},
    {"", " was turned away.",
     "{} was turned away.", false},
    {"Copied the ", "",
     "Copied the {}", true},
    {"Joining ", "...",
     "Joining {}...", false},
    {"No ", " yet",
     "No {} yet", true},
    {"NG+ ", "",
     "NG+ {}", false},
    {"To: ", "",
     "To: {}", false},
    // (0.11.9, ui-tabs)
    {"Your game: ", " asks",
     "Your game: {} asks", false},
    {"Your game: ", " ask",
     "Your game: {} ask", false},
    {"", " (host)",
     "{} (host)", false},
    {"", " degrees",
     "{} degrees", false},
    {"Left and Right: round the colour wheel, ", " degrees a press (red, yellow, green, cyan, blue, magenta, red).",
     "Left and Right: round the colour wheel, {} degrees a press (red, yellow, green, cyan, blue, magenta, red).", false},
    {"Left and Right: from grey (0%) to the full colour (100%), ", "% a press.",
     "Left and Right: from grey (0%) to the full colour (100%), {}% a press.", false},
    {"Left and Right: from black (0%) to the brightest (100%), ", "% a press.",
     "Left and Right: from black (0%) to the brightest (100%), {}% a press.", false},
};

// The middle of `text` when it fits `shape`; false when it does not.
bool Split(const std::string_view text, const Shape& shape, std::string_view* middle) {
    const std::string_view before = shape.before, after = shape.after;
    if (text.size() < before.size() + after.size()) {
        return false;
    }
    if (text.substr(0, before.size()) != before) {
        return false;
    }
    if (after.empty() ? false : text.substr(text.size() - after.size()) != after) {
        return false;
    }
    *middle = text.substr(before.size(), text.size() - before.size() - after.size());
    return !middle->empty();
}

}  // namespace

std::string Tr(std::string_view en) {
    return Tr(Current(), en);
}


// ---- Ours, on top of the co-op release before this one: lines built from two or more pieces ----
std::string PlaceIn(const Lang* lang, std::string_view en);

struct SplitShape {
    const char* pieces[8];
    int words;    // bit i: part i is a word of the table too (a preset's name, an age)
    int count;    // pieces used
    const char* key;
    int places = 0;   // bit i: part i is a place of the game (a scene: "Hyrule Field"), the rest are names, as they are
};
bool SplitAll(std::string_view text, const SplitShape& shape, std::string_view* parts) {
    if (shape.count < 2 || shape.count > 8) {
        return false;
    }
    const std::string_view first = shape.pieces[0];
    const std::string_view last = shape.pieces[shape.count - 1];
    if (text.size() < first.size() + last.size()) {
        return false;
    }
    if (!first.empty() && text.substr(0, first.size()) != first) {
        return false;
    }
    if (!last.empty() && text.substr(text.size() - last.size()) != last) {
        return false;
    }
    std::size_t at = first.size();
    const std::size_t end = text.size() - last.size();
    for (int i = 1; i < shape.count - 1; ++i) {
        const std::string_view piece = shape.pieces[i];
        const std::size_t found = text.find(piece, at);
        if (found == std::string_view::npos || found >= end) {
            return false;
        }
        parts[i - 1] = text.substr(at, found - at);
        at = found + piece.size();
    }
    parts[shape.count - 2] = text.substr(at, end - at);
    return true;
}

std::string FillAll(const char* text, const std::string_view* parts, int count);

bool CountsLine(const Lang* lang, std::string_view text, std::string& out) {
    static constexpr const char* kWords[] = {"items", "songs", "keys", "maps and compasses",
                                             "heart containers", "tokens", "other things"};
    std::string result;
    std::size_t at = 0;
    bool any = false;
    while (at < text.size()) {
        std::size_t comma = text.find(", ", at);
        if (comma == std::string_view::npos) {
            comma = text.size();
        }
        const std::string_view piece = text.substr(at, comma - at);
        const std::size_t space = piece.find(' ');
        if (space == std::string_view::npos || space == 0) {
            return false;
        }
        for (char c : piece.substr(0, space)) {
            if (c < '0' || c > '9') {
                return false;
            }
        }
        const std::string_view word = piece.substr(space + 1);
        bool known = false;
        for (const char* w : kWords) {
            if (word == w) {
                known = true;
                break;
            }
        }
        if (!known) {
            return false;
        }
        std::string key = "{} ";
        key += std::string(word);
        const Entry* entry = Find(*lang, key);
        if (entry == nullptr) {
            return false;
        }
        const std::string counted(piece.substr(0, space));
        result += any ? Tr(lang, ", ") : std::string();
        result += Fill(entry->text, counted);
        any = true;
        at = comma == text.size() ? text.size() : comma + 2;
    }
    if (!any) {
        return false;
    }
    out = std::move(result);
    return true;
}

namespace {

// A pickup notice (coop/host/src/notify.cpp, Notifier::Take): "<name> <clause>[, <clause>...][<end>]".
// One clause per pickup ("got the map (Deku Tree)", "learned Zelda's Lullaby"); a group of items
// is one clause with its names joined by ", the " ("got the Bombs, the Deku Nuts"); several
// pickups of one kind are clauses joined by ", "; the end is the last pickup's (" - the group has 2").
// Each clause is read by its own start and end, the most specific one that fits: a line read by the
// first start that fits took "got the map (Deku Tree)" for an item called "map (Deku Tree".
struct Clause {
    const char* start;
    const char* end;
    const char* key;   // the table's clause; {} is the data between start and end
    bool words;        // the data is names of the table (items, songs, dungeons)
};
constexpr Clause kClauses[] = {
    {"got the map (", ")", "got the map ({})", true},
    {"got the compass (", ")", "got the compass ({})", true},
    {"got the Boss Key (", ")", "got the Boss Key ({})", true},
    {"found a Small Key (", ")", "found a Small Key ({})", true},
    {"got a Gold Skulltula token (", ")", "got a Gold Skulltula token ({})", false},
    {"got a Heart Container", "", "got a Heart Container", false},
    {"learned ", "", "learned {}", true},
    {"got the ", "", "got the {}", true},
    {"opened a chest", "", "opened a chest", false},
    {"got the heart container for everyone", "", "got the heart container for everyone", false},
};

// The line's end, as notify.cpp writes it; `number` when the end carries a count.
struct End {
    const char* en;
    const char* key;
    bool number;
};
constexpr End kEnds[] = {
    {" - you got one too!", " - you got one too!", false},
    {" - you got them too!", " - you got them too!", false},
    {" - your max health went up", " - your max health went up", false},
    {" - the group has ", " - the group has {}", true},
};

bool StartsWith(std::string_view text, std::string_view start) {
    return text.size() >= start.size() && text.substr(0, start.size()) == start;
}

// The most specific clause `text` is (the longest start and end that fit); nullptr when none.
const Clause* ClauseOf(std::string_view text, std::string_view* data) {
    const Clause* best = nullptr;
    std::size_t best_fixed = 0;
    for (const Clause& c : kClauses) {
        const std::string_view start = c.start, end = c.end;
        if (!StartsWith(text, start) || text.size() < start.size() + end.size() ||
            text.substr(text.size() - end.size()) != end) {
            continue;
        }
        const std::string_view middle = text.substr(start.size(), text.size() - start.size() - end.size());
        const bool has_data = std::string_view(c.key).find("{}") != std::string_view::npos;
        if (has_data == middle.empty()) {
            continue;   // "got a Heart Container" has no data; "got the " needs one
        }
        if (best == nullptr || start.size() + end.size() > best_fixed) {
            best = &c;
            best_fixed = start.size() + end.size();
            *data = middle;
        }
    }
    return best;
}

// A name the notice gives: a player's name as it is; the stand-ins notify.cpp
// writes when it has none ("Someone", "Player 3") in the table's words.
std::string Who(const Lang* lang, std::string_view who) {
    if (who == "Someone" || who == "A player" || (StartsWith(who, "Player ") && who.size() > 7 &&
                             who.find_first_not_of("0123456789", 7) == std::string_view::npos)) {
        return Tr(lang, who);
    }
    return std::string(who);
}

// A word of the line's data (an item, a song, a dungeon) in the table's words, or as it is.
std::string Word(const Lang* lang, std::string_view en) {
    if (const Entry* e = Find(*lang, en)) {
        return e->text;
    }
    return PlaceIn(lang, en);
}

bool PickupLine(const Lang* lang, std::string_view text, std::string& out) {
    // The line's end, and the count it carries.
    const End* end = nullptr;
    std::string_view count;
    std::string_view body = text;
    for (const End& e : kEnds) {
        const std::string_view en = e.en;
        if (e.number) {
            const std::size_t at = body.rfind(en);
            if (at == std::string_view::npos || at + en.size() == body.size() ||
                body.find_first_not_of("0123456789", at + en.size()) != std::string_view::npos) {
                continue;
            }
            count = body.substr(at + en.size());
            body = body.substr(0, at);
        } else {
            if (body.size() <= en.size() || body.substr(body.size() - en.size()) != en) {
                continue;
            }
            body = body.substr(0, body.size() - en.size());
        }
        end = &e;
        break;
    }
    // The name: up to the first " <clause start>".
    std::size_t name_end = std::string_view::npos;
    for (const Clause& c : kClauses) {
        const std::string start = std::string(" ") + c.start;
        const std::size_t at = body.find(start);
        if (at != std::string_view::npos && at > 0 && at < name_end) {
            name_end = at;
        }
    }
    if (name_end == std::string_view::npos) {
        return false;
    }
    const std::string who = Who(lang, body.substr(0, name_end));
    body = body.substr(name_end + 1);
    // The clauses: split at ", " where a clause starts (", the " goes on a group of items).
    std::vector<std::string_view> clauses;
    for (std::size_t from = 0;;) {
        std::size_t cut = std::string_view::npos;
        for (std::size_t at = body.find(", ", from); at != std::string_view::npos; at = body.find(", ", at + 1)) {
            bool starts = false;
            for (const Clause& c : kClauses) {
                starts = starts || StartsWith(body.substr(at + 2), c.start);
            }
            if (starts) {
                cut = at;
                break;
            }
        }
        clauses.push_back(body.substr(from, cut == std::string_view::npos ? cut : cut - from));
        if (cut == std::string_view::npos) {
            break;
        }
        from = cut + 2;
    }
    struct Read {
        const Clause* clause;
        std::string data;
    };
    std::vector<Read> reads;
    for (const std::string_view clause : clauses) {
        std::string_view data;
        const Clause* c = ClauseOf(clause, &data);
        if (c == nullptr) {
            return false;   // not a pickup notice, or one this table cannot read: as it is
        }
        std::string said(data);
        if (c->words) {
            // each name in the table's words; a group of items joined the table's way
            said.clear();
            for (std::size_t from = 0;;) {
                const std::size_t at = data.find(", the ", from);
                if (from != 0) {
                    said += Tr(lang, ", the ");
                }
                said += Word(lang, data.substr(from, at == std::string_view::npos ? at : at - from));
                if (at == std::string_view::npos) {
                    break;
                }
                from = at + 6;
            }
        }
        reads.push_back({c, std::move(said)});
    }
    // One clause: the whole line's own sentence, when the table has it.
    if (reads.size() == 1) {
        const std::string key = std::string("{} ") + reads[0].clause->key + (end != nullptr ? end->key : "");
        if (const Entry* e = Find(*lang, key)) {
            std::string_view parts[3];
            int n = 0;
            parts[n++] = who;
            if (std::string_view(reads[0].clause->key).find("{}") != std::string_view::npos) {
                parts[n++] = reads[0].data;
            }
            if (end != nullptr && end->number) {
                parts[n++] = count;
            }
            out = FillAll(e->text, parts, n);
            return true;
        }
    }
    // Several (or a sentence the table lacks): the name, each clause, then the end.
    std::string line = who + " ";
    for (std::size_t i = 0; i < reads.size(); ++i) {
        const Entry* e = Find(*lang, reads[i].clause->key);
        if (e == nullptr) {
            return false;
        }
        if (i != 0) {
            line += Tr(lang, ", ");
        }
        line += Fill(e->text, reads[i].data);
    }
    if (end != nullptr) {
        const Entry* e = Find(*lang, end->key);
        if (e == nullptr) {
            return false;
        }
        line += Fill(e->text, count);
    }
    out = std::move(line);
    return true;
}

}  // namespace

bool NoticeLine(const Lang* lang, std::string_view text, std::string& out) {
    const auto find = [&](std::string_view key) { return Find(*lang, key); };

    // "Your friend's game turned this one away: <reason>."
    {
        const std::string_view before = "Your friend's game turned this one away: ";
        const std::string_view after = ".";
        if (text.size() > before.size() + after.size() && text.substr(0, before.size()) == before &&
            text.substr(text.size() - after.size()) == after) {
            const std::string reason(text.substr(before.size(), text.size() - before.size() - after.size()));
            if (const Entry* e = find("Your friend's game turned this one away: {}")) {
                std::string said = reason;
                if (const Entry* r = Find(*lang, reason)) {
                    said = r->text;
                }
                out = Fill(e->text, said);
                return true;
            }
        }
    }

    // "<name> loaded a save - the group follows it (<n> changed)": two data
    {
        const std::string_view a = " loaded a save - the group follows it (";
        const std::string_view b = " changed)";
        const std::size_t i = text.find(a);
        if (i != std::string_view::npos && i > 0 && text.size() >= i + a.size() + b.size() &&
            text.substr(text.size() - b.size()) == b) {
            const std::string who = Who(lang, text.substr(0, i));
            const std::string count(text.substr(i + a.size(), text.size() - i - a.size() - b.size()));
            if (const Entry* e = find("{} loaded a save - the group follows it ({} changed)")) {
                std::string said = count;
                if (std::string counts; CountsLine(lang, count, counts)) {
                    said = counts;   // "3 items" in the table's words
                }
                const std::string_view parts_in[2] = {who, said};
                out = FillAll(e->text, parts_in, 2);
                return true;
            }
        }
    }
    return PickupLine(lang, text, out);
}

std::string FillAll(const char* text, const std::string_view* parts, int count) {
    std::string out;
    int used = 0;
    const std::string_view t(text);
    for (std::size_t i = 0; i < t.size();) {
        if (t[i] == '{' && i + 1 < t.size() && t[i + 1] == '}') {
            if (used < count) {
                out += parts[used++];
            }
            i += 2;
        } else {
            out += t[i];
            ++i;
        }
    }
    return out;
}

constexpr SplitShape kSplitShapes[] = {
    // the host's difficulty notice (coop_difficulty.cpp Describe): numbers, plus the preset or the player count
    {{"Difficulty: ", " (", " players): life ", "%, damage ", "%, enemies ", "%; bosses: life ", "%, damage ", "%"}, 1, 8, "Difficulty: {} ({} players): life {}%, damage {}%, enemies {}%; bosses: life {}%, damage {}%", 0},
    {{"Difficulty: ", " (", " player): life ", "%, damage ", "%, enemies ", "%; bosses: life ", "%, damage ", "%"}, 1, 8, "Difficulty: {} ({} player): life {}%, damage {}%, enemies {}%; bosses: life {}%, damage {}%", 0},
    {{"Difficulty: ", ": life ", "%, damage ", "%, enemies ", "%"}, 1, 5, "Difficulty: {}: life {}%, damage {}%, enemies {}%", 0},
    // /teleport's lines (coop_teleport.cpp)
    {{"teleport: going to ", " in ", ""}, 0, 3, "teleport: going to {} in {}", 2},
    {{"teleport: ", " has gone on to ", "; you are where they were. Type /teleport again to follow", ""}, 0, 3, "teleport: {} has gone on to {}; you are where they were. Type /teleport again to follow", 2},
    {{"teleport: ", " is in ", ", a place for ", " Link; yours is ", "", ""}, 12, 5, "teleport: {} is in {}, a place for {} Link; yours is {}", 2},
    {{"teleport: ", " is ", " Link and you are ", ": no teleport to another age's Link", ""}, 6, 4, "teleport: {} is {} Link and you are {}: no teleport to another age's Link", 0},
    {{"teleport: ", " is busy now; you are where they were", ""}, 0, 2, "teleport: {} is busy now; you are where they were", 0},
    {{"teleport: no answer from ", "; you are where they were", ""}, 0, 2, "teleport: no answer from {}; you are where they were", 0},
    {{"teleport: no answer from ", " (an older build, or their game is busy)", ""}, 0, 2, "teleport: no answer from {} (an older build, or their game is busy)", 0},
    {{"teleport: ", " is in a dungeon: you may need its items to get on from there", ""}, 0, 2, "teleport: {} is in a dungeon: you may need its items to get on from there", 0},
    {{"teleport: ", " is in ", ", a place /teleport cannot load (no start point known there)", ""}, 0, 3, "teleport: {} is in {}, a place /teleport cannot load (no start point known there)", 2},
    {{"teleport: stopped: you left ", ""}, 0, 2, "teleport: stopped: you left {}", 1},
    {{"teleport: stopped: ", " left", ""}, 0, 2, "teleport: stopped: {} left", 0},
    {{"teleport: ", " is coming to you", ""}, 0, 2, "teleport: {} is coming to you", 0},
    {{"teleport: asking ", " where they are", ""}, 0, 2, "teleport: asking {} where they are", 0},
    {{"teleport: next to ", ""}, 0, 2, "teleport: next to {}", 0},
    // the group's sync lines (coop/host/src/notify.cpp): its counts ("2 items, 1 songs") each in the table's words
    {{"Synced with the group: ", ""}, 0, 2, "Synced with the group: {}", 0},
    {{"...and ", " more from the group", ""}, 0, 2, "...and {} more from the group", 0},
    // the lobby's and the mods' notes
    {{"", ": not connected", ""}, 0, 2, "{}: not connected", 0},
    {{"", ": only the host can do that", ""}, 0, 2, "{}: only the host can do that", 0},
    {{"", ": could not be sent", ""}, 0, 2, "{}: could not be sent", 0},
    // the reason is a line of the table too (coop/net/src/client.cpp's full sentences)
    {{"refused: ", ""}, 1, 2, "refused: {}", 0},
    {{"Mods: yours differ from the host's (", "): see the Mods tab", ""}, 0, 2, "Mods: yours differ from the host's ({}): see the Mods tab", 0},
    {{"Mods: player ", " (", ") has ", " mods unlike yours", ""}, 0, 4, "Mods: player {} ({}) has {} mods unlike yours", 0},
    {{"Mods: player ", " has ", " mods unlike yours", ""}, 0, 3, "Mods: player {} has {} mods unlike yours", 0},
    {{"Mods: player ", " has ", " mod unlike yours", ""}, 0, 3, "Mods: player {} has {} mod unlike yours", 0},
    {{"Mods: player ", " (", ") has ", " mod unlike yours", ""}, 0, 4, "Mods: player {} ({}) has {} mod unlike yours", 0},
    // New Game+'s help while unlocked (coop_pause_menu.cpp): the hearts kept, then the level now.
    {{"Start a new file with this on: you keep your ", " hearts, and enemies and bosses get 50% more life and 25% more damage for each level (up to NG+ ", " now). In a game you host your level counts for everyone. Off: the game as it is.", "", "", "", ""}, 0, 4, "Start a new file with this on: you keep your {} hearts, and enemies and bosses get 50% more life and 25% more damage for each level (up to NG+ {} now). In a game you host your level counts for everyone. Off: the game as it is.", 0},
    {{"Let in ", " (+", ")"}, 0, 3, "Let in {} (+{})", 0},
    {{"More players (", "/", ")"}, 0, 3, "More players ({}/{})", 0},
    {{"Local games (", ")"}, 0, 2, "Local games ({})", 0},
    {{"Online games (", ")"}, 0, 2, "Online games ({})", 0},
    {{"Next page (", "/", ")"}, 0, 3, "Next page ({}/{})", 0},
    {{"teleport: ", " refused (reason ", ")"}, 0, 3, "teleport: {} refused (reason {})", 0},
    {{"The text was longer than this setting takes (", "): the end was left out."}, 0, 2, "The text was longer than this setting takes ({}): the end was left out.", 0},
    {{"That text is longer than this setting takes (", "): nothing was changed."}, 0, 2, "That text is longer than this setting takes ({}): nothing was changed.", 0},
    {{"New Game+ ", ": start a new file to play it (your hearts carry over)."}, 0, 2, "New Game+ {}: start a new file to play it (your hearts carry over).", 0},
    {{"Left and Right: less or more of it, ", " a press (0 to 255)."}, 0, 2, "Left and Right: less or more of it, {} a press (0 to 255).", 0},
    // (0.11.8's screens, PR #308)
    {{"Public games (", ")"}, 0, 2, "Public games ({})", 0},
    {{"This network (", ")"}, 0, 2, "This network ({})", 0},
    // (0.11.9, ui-tabs)
    {{"", " (page ", " of ", ")"}, 1, 4, "{} (page {} of {})", 0},
    // (row 264: every game list's page line, coop_list_pages.h; the game's ZL and ZR letters around it are added after)
    {{"Page ", "/", ""}, 0, 3, "Page {}/{}", 0},
    // (a page's header: the page's name and, when its rows take more than one
    // page, "  < 1 of 3 >"; the name is the table's word, the two numbers as
    // they are)
    {{"", "  < ", " of ", " >"}, 1, 4, "{}  < {} of {} >", 0},
    // (the Mods tab's typing hint: what was typed, in characters and in bytes)
    {{"", " characters (", " of ", " bytes)"}, 0, 4, "{} characters ({} of {} bytes)", 0},
};
std::string PlaceIn(const Lang* lang, std::string_view en) {
    if (lang == nullptr || lang->entries == nullptr) {
        return std::string(en);
    }
    const bool traditional = std::string_view(lang->code) == "zh-Hant";
    for (const PlaceName& p : kPlaces) {
        if (en == p.en) {
            return traditional ? p.hant : p.hans;
        }
    }
    return std::string(en);
}


// A line of a name and an end ("Saria left"): the bare ends are the shortest
// shapes there are, so a line whose own form starts before them is never
// theirs. The teleport's "<name> left" (coop_teleport.cpp: "teleport: stopped:
// <name> left") reads as one if these are tried first: it was translated as
// "传送：已停下：Saria 离开了" with the name as the middle.
bool NamedLine(const std::string_view text) {
    // Every notice the tab writes as "<name> ..." is a name the game's own
    // players have: a name never holds a colon, and every line that only looks
    // like one has its own fixed start.
    constexpr std::string_view kNotNames[] = {
        "teleport: ", "lobby: ", "Mods: ", "refused: ", "Difficulty: ", "Your friend's game turned this one away: ",
        "Co-op is on: ", "Hosting: ", "Join ", "Copied: ", "Getting ", "Loading ", "Multiplayer: ", "Press ",
        "Friends on your ", "No ", "server ", "and ", "room ", "pack ", "chat ", "game ", "the ",
    };
    for (const std::string_view p : kNotNames) {
        if (text.starts_with(p)) {
            return false;
        }
    }
    return true;
}

std::string Tr(const Lang* lang, std::string_view en) {
    if (lang == nullptr || lang->entries == nullptr) {
        return std::string(en);
    }
    if (const Entry* entry = Find(*lang, en)) {
        return entry->text;
    }
    // "server <note>": the note is itself a line of the tab (the refusal line,
    // "refused: <reason>", made by this same Tr), so it is translated again and
    // put after the table's "server". The result of that recursion is a line Tr
    // made, not a key: it is not looked up a third time.
    if (en.size() > 7 && en.substr(0, 7) == "server ") {
        const std::string note = Tr(lang, en.substr(7));
        if (const Entry* e = Find(*lang, "server {}")) {
            return std::string(e->text).replace(std::string(e->text).find("{}"), 2, note);
        }
    }
    // A notice of the chat (a pickup, a save the group follows, a refusal) first: its
    // reader takes only a whole line of its own form, while a shape with an empty end
    // ("Player {}") takes any line that starts so ("Player 3 got a Heart Container ...").
    if (std::string notice; NoticeLine(lang, en, notice)) {
        return notice;
    }
    // A line built around a number, a name or a code: the table's shape for it
    // fills in what the tab put there. Its middle, when it is a word of the
    // table too ("invite code", "hosting"), is translated as well.
    //
    // The most specific shape wins: the one with the most fixed text, over both lists.
    // "teleport: stopped: Saria left" is the teleport's line, not "{} left" around a
    // name "teleport: stopped: Saria" (the first shape that fitted used to win, so a
    // short end like " left" took any line that ended in it).
    const Shape* best_shape = nullptr;
    std::string_view middle;
    std::size_t shape_fixed = 0;
    for (const Shape& shape : kShapes) {
        std::string_view m;
        const std::size_t fixed = std::strlen(shape.before) + std::strlen(shape.after);
        // "<name> joined" / "<name> left" (a bare end): only for a line that is a
        // name and that end (NamedLine), never for a line of the tab's own that ends so.
        const bool bare = shape.before[0] == '\0' && (std::string_view(shape.after) == " joined" ||
                                                      std::string_view(shape.after) == " left");
        if (bare && !NamedLine(en)) {
            continue;
        }
        if (Split(en, shape, &m) && (best_shape == nullptr || fixed > shape_fixed)) {
            best_shape = &shape;
            middle = m;
            shape_fixed = fixed;
        }
    }
    const SplitShape* best_split = nullptr;
    std::string_view parts[7];
    std::size_t split_fixed = 0;
    for (const SplitShape& shape : kSplitShapes) {
        std::string_view p[7];
        if (!SplitAll(en, shape, p)) {
            continue;
        }
        std::size_t fixed = 0;
        for (int i = 0; i < shape.count; ++i) {
            fixed += std::strlen(shape.pieces[i]);
        }
        if (best_split == nullptr || fixed > split_fixed) {
            best_split = &shape;
            std::copy(std::begin(p), std::end(p), std::begin(parts));
            split_fixed = fixed;
        }
    }
    if (best_shape != nullptr && (best_split == nullptr || shape_fixed >= split_fixed)) {
        const Shape& shape = *best_shape;
        std::string_view text = middle;
        std::string kept;
        if (shape.words) {
            if (const Entry* word = Find(*lang, middle)) {
                text = word->text;
            }
        } else {
            // A name (a player's, a room's, a mod's) goes in as it is: only the stand-ins the game writes when it has none
            // ("Someone", "Player 3") are the table's words. Never the name looked up: a player called "Link" or
            // "Hyrule Field" stays so.
            kept = Who(lang, middle);
            text = kept;
        }
        if (const Entry* entry = Find(*lang, shape.key)) {
            return Fill(entry->text, text);
        }
        // (the table knows the ends but not the whole line: the ends in that
        // language, the middle as it is)
        return Tr(lang, shape.before) + std::string(text) + Tr(lang, shape.after);
    }
    if (best_split != nullptr) {
        const SplitShape& shape = *best_split;
        std::string filled[7];
        std::string_view views[7];
        for (int i = 0; i < shape.count - 1; ++i) {
            filled[i] = std::string(parts[i]);
            if ((shape.words & (1 << i)) != 0) {
                filled[i] = Tr(lang, parts[i]);
            } else if ((shape.places & (1 << i)) != 0) {
                filled[i] = PlaceIn(lang, parts[i]);   // a scene the game names ("Hyrule Field")
            } else if (std::string counts; CountsLine(lang, parts[i], counts)) {
                filled[i] = counts;   // "2 items, 1 keys": each count in its own words
            } else {
                filled[i] = Who(lang, parts[i]);   // a name as it is (the stand-ins "Someone", "Player 3" in the table's words)
            }
            views[i] = filled[i];
        }
        if (const Entry* entry = Find(*lang, shape.key)) {
            return FillAll(entry->text, views, shape.count - 1);
        }
        return std::string(en);
    }
    // A place's name the game wrote (places.json): its own table (see below), so a
    // chat line or a label that carries one reads in the same language as the HUD.
    if (const std::string place = PlaceIn(lang, en); place != en) {
        return place;
    }
    return std::string(en);
}


std::string TrAround(std::string_view before, std::string_view text, std::string_view after) {
    std::string probe(before);
    probe += '';   // (a middle no table line, shape or place has)
    probe += after;
    std::string line = Tr(probe);
    const std::size_t at = line.find('');
    if (at == std::string::npos) {
        return std::string(before) + std::string(text) + std::string(after);
    }
    return line.replace(at, 1, text);
}

// A place's name in the table's language (places.json's English); the name as
// it is when the table has no line for it, and for English.
std::string Place(std::string_view en) {
    const Lang* lang = Current();
    if (lang == nullptr || lang->entries == nullptr) {
        return std::string(en);
    }
    const bool traditional = std::string_view(lang->code) == "zh-Hant";
    for (const PlaceName& p : kPlaces) {
        if (en == p.en) {
            return traditional ? p.hant : p.hans;
        }
    }
    return std::string(en);
}

}  // namespace CoopI18n