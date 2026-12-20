# SingleScreen: design credit

TriAevum's single-screen HUD and its controls follow the design of
**SingleScreen 3.0** (the successor of TopScreen / Single Screen Experience for
The Legend of Zelda: Ocarina of Time 3D, by **M-1** / rlgcarrot,
<https://gamebanana.com/mods/695893>). TriAevum reimplements that design as
its own code. The HUD's pictures are taken at run time from the player's own
game data or drawn by TriAevum; nothing of SingleScreen 3.0's files is
included.

The Roll dash move (holding the action button after a roll to keep running
faster) likewise follows the design of SingleScreen's Roll Dash. It is
TriAevum's own code and plays Link's own animations; no file of SingleScreen
is used for it.

The dialogue font does not come from SingleScreen either: the sharper font
shown in its place is drawn at run time, on the player's machine, from the
game's own 16-pixel font by TriAevum's own generator. No file of SingleScreen
is distributed.

Not distributed: the SingleScreen archives themselves, their IPS patch and ARM
payload (TriAevum reimplements the behavior as typed host code), the
low-resolution UI atlas `custom_ui01.ctxb`, the Link animations
`zelda_link_ext.zar`, the HD Latin font `ltn16.qbf` of SingleScreen 3.1,
`sys8.qbf`, and the HD UI atlas (by chubbycubby). Forge
takes the HD UI atlas from chubbycubby's HD UI texture pack when the user
obtains it (`LICENSES/OoT3D-Vanilla-UI-HUD.md`).

The original game, its characters and its assets belong to Nintendo; these
files are not a license to any of them.
