#!/usr/bin/env python3
"""The site's one-game pages: fireflyk64.github.io/raptor, /tv and /vega (docs/quickplay.md).

    scripts/make-quick-pages.py web/index.html OUT_DIR BASE

The user, 2026-12-05: "users are saying it's too hard to navigate this very complex interface. I want those to use
roughly the same code as the dosbox url but be tuned to the specific games: the only game you can drag in is raptor (or
TV) respectively...the box is small and it's mostly demo ... there's just a play button which tries to find a game to
join and if none is available hosts one. as soon as there are 2 players or more the game auto launches ... These sub
pages should have prominent links to 'More dos games here'"; and "the overall dosbox/ game page must stay the same".

Each page is the multiplayer page itself (web/index.html, its scripts unchanged and served from /dosbox/: a <base>
points every address there), with `data-quick` on its body and a panel of its own over it: the game's name, a call
sign, Play, what is happening, the pilots, the picture, a small box for the full game's files, the link to every other
game.  The rest of the page is in the document as before but not shown (body.quick in the style below): web/wc.js's
"one-game page" section drives it.  /dosbox/ never has data-quick, and nothing of this is in its copy.

OUT_DIR/<name>/index.html is written for each page, its <base> BASE ("../dosbox/" on the site, where the page is a
sibling of /dosbox/; "../../" for web/dist/quick/<name>/, served beside the build).
"""
import html, os, re, sys

MORE = "More DOS games here"

PAGES = [
    {
        "dir": "raptor", "game": "rap", "title": "Raptor: Call of the Shadows", "short": "Raptor",
        "sub": "Call of the Shadows &middot; co-op in your browser, up to 4 pilots",
        "credit": 'Free shareware by Cygnus Studios, published by Apogee (1994): <a href="demos/1rap12.zip">1rap12.zip</a>, exactly as released.',
        "full": 'Have the full game? <a href="https://store.steampowered.com/app/358360/" target="_blank" rel="noopener">Raptor, 1994 Classic Edition</a> on Steam: <b>Manage &rsaquo; Browse local files</b>, zip that folder and drop the zip here.',
        "keys": "<b>Keys:</b> arrows fly, <kbd>Ctrl</kbd> fires, <kbd>Alt</kbd> special weapon, <kbd>Space</kbd> next special, right <kbd>Shift</kbd> mega bomb, <kbd>P</kbd> pause. A gamepad works too. On a phone: the pad steers, Fire shoots.",
        "making": ("../makingraptor/", "How it works: making Raptor co-op"),
        "how": "Press Play: you join the pilots who are flying (your game catches up with them in a moment), or wait for one yourself; the wave starts as soon as two of you are in, under your call sign, or start now and the others join you. Anyone can leave: the others fly on.",
        "options": '<label id="qOutLabel" title="A pilot shot down is out alone (the others fly on, and the pilot joins them again at the next launch, caught up), or the wave ends for everybody flying it. The word of the room\'s lowest seat counts">Shot down: <select id="qOut"><option value="one">only that pilot is out</option><option value="all">the wave ends for everybody</option></select></label>',
    },
    {
        "dir": "tv", "game": "tv", "title": "Terminal Velocity", "short": "Terminal Velocity",
        "sub": "co-op in your browser, up to 4 pilots",
        "credit": 'Free shareware by Terminal Reality, published by 3D Realms (Apogee) (1995): <a href="demos/3dtv12.zip">3dtv12.zip</a>, exactly as released.',
        "full": 'Have the full game? <a href="https://www.gog.com/en/game/terminal_velocity_boosted_edition" target="_blank" rel="noopener">Terminal Velocity</a> on GOG: drop its &ldquo;Legacy&rdquo; installer (<b>setup_terminal_velocity_1.2_&hellip;.exe</b>) here.',
        "keys": "<b>Keys:</b> arrows steer, <kbd>A</kbd>/<kbd>Z</kbd> speed, <kbd>Space</kbd> fires, <kbd>1</kbd>&ndash;<kbd>7</kbd> weapons, <kbd>Alt</kbd> afterburner, keypad <kbd>7</kbd>/<kbd>9</kbd> roll, <kbd>0</kbd> talk. A gamepad works too (the right stick rolls). On a phone: the pad steers, Fire shoots.",
        "making": ("../makingtv/", "How it works: making Terminal Velocity co-op"),
        # (the user, 2026-12-07: "a low detail mode that turns down shadows to basic and turns off debris", "a checkbox
        # that people can check before (or while) the game is running near fullscreen": web/wc.js's #qLow)
        "low": True,
        # (the user, 2026-12-13, of the reinforcements made for every pilot: "keep them to game defaults unless a player
        # chooses a special hard option": web/wc.js's #qHard, the same choice as /dosbox's #tvHard)
        "hard": True,
        # (the user, 2026-12-08: split screen built into the game, "a button next to play solo be play splitscreen":
        # two pilots at one keyboard, side by side; web/wc.js's quickSplit, src/cpu/wcnet_tv_split.cpp)
        "split": True,
        "how": "Press Play: you join the pilots who are flying, in their level as it stands (their yellow brackets show where they are), or wait for one yourself; the first level starts as soon as two of you are in, under your call sign, or start now and the others join you. Anyone can leave: the others fly on.",
    },
    {
        "dir": "vega", "game": "rv", "title": "RetroVega", "short": "RetroVega",
        "sub": "a new DOS space-combat game &middot; co-op in your browser",
        "credit": "Free: our own game, built into this site (open data from the Vega Strike universe).",
        "full": "",
        "keys": "<b>Keys:</b> mouse or arrows steer, <kbd>Space</kbd> or the left button fires, <kbd>Enter</kbd> missile, <kbd>Tab</kbd> afterburner, <kbd>+</kbd>/<kbd>-</kbd> speed, <kbd>T</kbd> target, <kbd>N</kbd> nav, <kbd>A</kbd> autopilot, <kbd>C</kbd> comms, <kbd>0</kbd> talk. On a phone: the pad steers, Fire shoots.",
        "how": "Press Play: you join a pilot who is flying or waiting, or wait for one yourself. The first mission's flight starts as soon as two of you are in, under your call sign; or start now and fly it alone.",
    },
]

STYLE = """
  /* The one-game page (scripts/make-quick-pages.py): only its panel and the picture are shown. */
  body.quick main > :not(#quick):not(#flight) { display: none !important; }
  body.quick #flight { border: 0; padding: 0; margin-top: 8px; background: none; }
  body.quick #flight > :not(#stage) { display: none !important; }
  body.quick #flight::before, body.quick #flight::after { display: none !important; }
  body.quick #stage { display: block; }
  body.quick #log { display: none; }
  body.quick:not(.flying) #flight { display: none; }
  body.quick #screen { width: min(calc(100vw - 24px), calc((100vh - 120px) * var(--screen-w, 640) / var(--screen-h, 400)), 960px); margin: 0 auto; }
  body.quick main { max-width: 980px; }
  #quick { display: grid; gap: 10px; }
  #qTop { display: flex; flex-wrap: wrap; align-items: baseline; gap: 4px 14px; border-bottom: 1px solid var(--line2); padding: 4px 2px 8px; }
  #qTop h1 { margin: 0; color: var(--amber); font: italic 800 26px/1 Eurostile, "Bank Gothic", "Segoe UI", system-ui, sans-serif; letter-spacing: .14em; text-transform: uppercase; }
  #qTop .sub { color: var(--muted); font-size: 11px; letter-spacing: .12em; text-transform: uppercase; }
  #qMore { margin-left: auto; font-weight: 700; color: #1c1300; background: var(--amber); border: 1px solid var(--amber2); padding: 6px 12px; text-decoration: none; white-space: nowrap; }
  #qMore:hover, #qMore:focus-visible { background: #ffe07a; }
  /* (a page with a making-of post: a green How it works beside it, in place of the links, the pilots and the how-to
     lines -- the user, 2026-12-07, for /tv and /raptor: "instead a green button to the left of More DOS games") */
  #qBtns { margin-left: auto; display: flex; flex-wrap: wrap; align-items: center; gap: 8px; }
  #qBtns #qMore { margin-left: 0; }
  /* (in the style of Start now, the page's button.secondary: the user, "this is the style of button for HOW IT WORKS") */
  #qHowBtn { display: inline-block; padding: 8px 14px; border: 1px solid var(--green2); background: #0a2015; color: var(--green); text-decoration: none; white-space: nowrap;
    font: 700 13px/1 var(--mono); letter-spacing: .12em; text-transform: uppercase;
    clip-path: polygon(7px 0, 100% 0, 100% calc(100% - 7px), calc(100% - 7px) 100%, 0 100%, 0 7px); }
  #qHowBtn:hover, #qHowBtn:focus-visible { background: #113a23; color: #c9ffdc; }
  #qPlayRow { display: flex; flex-wrap: wrap; align-items: center; gap: 10px; }
  #qPlayRow label { display: flex; align-items: center; gap: 8px; color: var(--muted); text-transform: uppercase; font-size: 11px; letter-spacing: .1em; }
  #qCallsign { width: 12em; font: inherit; font-size: 16px; padding: 8px 10px; }
  #qPlay { font-size: 20px; font-weight: 800; letter-spacing: .2em; padding: 10px 34px; text-transform: uppercase; }
  #qNow, #qFull { font-size: 13px; padding: 8px 14px; }
  #qPlayRow #qLowLabel, #qPlayRow #qHardLabel { flex: 0 0 auto; cursor: pointer; color: var(--green); }
  #qSplit { font-weight: 700; letter-spacing: .08em; border-top-right-radius: 0; border-bottom-right-radius: 0; }
  #qSplitGroup { position: relative; display: inline-flex; }
  #qSplitMore { border-top-left-radius: 0; border-bottom-left-radius: 0; border-left: none; padding-left: 8px; padding-right: 8px; }
  #qSplitMenu { position: absolute; top: 100%; left: 0; z-index: 20; margin-top: 4px; }
  #qSplitMenu button { white-space: nowrap; }
  /* the split view: two games side by side (web/wc.js openSplitView), each a frame of this page */
  #splitView { position: fixed; inset: 0; z-index: 1000; background: #000; display: flex; flex-direction: column; outline: none; }
  #splitBar { display: flex; flex-wrap: wrap; gap: 6px 18px; align-items: center; padding: 4px 10px; font-size: 12px; color: var(--muted); }
  #splitBar b { color: var(--green); }
  #splitBar button { font-size: 12px; padding: 2px 10px; }
  #splitState { margin-left: auto; color: var(--green); }
  #splitPair { flex: 1; display: flex; min-height: 0; }
  #splitPair iframe { flex: 1; border: 0; min-width: 0; background: #000; }
  body.splitting { overflow: hidden; }
  /* a split screen's game: its picture alone, as large as its frame allows */
  body.splitpilot { overflow: hidden; background: #000; }
  body.splitpilot #quick { visibility: hidden; }
  body.splitpilot #screen { position: fixed; inset: 0; width: 100vw; height: 100vh; z-index: 50; background: #000; }
  body.splitpilot #canvas { width: 100%; height: 100%; aspect-ratio: auto; object-fit: contain; outline: none; }
  /* the narrow view (web/wc.js splitNarrowTick): the flown level's right 512 columns only, the rest off the frame */
  body.splitnarrow #screen { overflow: hidden; }
  body.splitnarrow #canvas { position: absolute; max-width: none; max-height: none; object-fit: fill; }
  /* the right pilot's cursor (web/wc.js splitCursor): a crosshair it flies towards, a dot where the middle is */
  #splitCursor, #splitCentre { position: absolute; pointer-events: none; transform: translate(-50%, -50%); z-index: 5; }
  #splitCursor svg { display: block; filter: drop-shadow(0 0 2px #000); }
  #splitCentre { width: 6px; height: 6px; border-radius: 50%; border: 1px solid rgba(125, 255, 160, .6); }
  body.splitpilot #canvas { cursor: none; }
  #qLow, #qHard { width: 16px; height: 16px; margin: 0; accent-color: var(--green); cursor: pointer; }
  #qState { min-height: 1.5em; color: var(--green); font-size: 14px; }
  #qState[data-state="error"] { color: var(--red); }
  #qPilots { color: var(--text); font-size: 13px; }
  /* (two links to click while waiting: the user, 2026-12-07, "link to the fireflyk64.github.io/dosbox for more games
     and to makingtv for how it works. As small/med links for people to click while waiting or to learn more") */
  #qLinks { margin: 0; font-size: 13px; display: flex; flex-wrap: wrap; gap: 4px 18px; }
  #qLinks a { color: var(--amber); }
  #qPilots:empty { display: none; }
  #qPilots b { color: var(--amber); font-weight: 700; }
  #quick .hint { margin: 0; color: var(--muted); font-size: 12px; }
  #qDrop { border: 1px dashed var(--line); padding: 6px 10px; font-size: 12px; color: var(--muted); display: flex; flex-wrap: wrap; gap: 6px 12px; align-items: center; }
  #qDrop.over { border-color: var(--amber); color: var(--amber); }
  #qDrop button { font-size: 12px; padding: 3px 10px; }
  #qSource { font-size: 12px; color: var(--muted); }
  #qOptions select { font: inherit; font-size: 12px; padding: 2px 4px; }
  #qSource[data-state="error"] { color: var(--red); }
  body.quick.flying #qPlayRow label:not(#qLowLabel), body.quick.flying #qPlay, body.quick.flying #qSplitGroup, body.quick.flying #qHow, body.quick.flying #qDrop, body.quick.flying #qCredit, body.quick.flying #qOptions { display: none; }
  @media (max-width: 600px) { #qMore, #qBtns { margin-left: 0; } #qPlay { flex: 1 1 100%; } #qCallsign { flex: 1; } #qPlayRow label { flex: 1 1 100%; } }
"""


def panel(p):
    options = f'\n    <p class="hint" id="qOptions">{p["options"]}</p>' if p.get("options") else ""
    # (relative to the page's <base>, /dosbox/: its folder, and a post beside it)
    links = '<a href="./">More games: Wing Commander, TIE Fighter, X-Wing, Privateer&hellip; &rarr;</a>'
    # (a game with a making-of post has a green How it works button in the header instead of the links line and the
    # how-to line: the user, 2026-12-07)
    making = p.get("making")
    if making:
        links += f' <a href="{making[0]}">{making[1]} &rarr;</a>'
    more = f'<a id="qMore" href="./">{MORE} &rarr;</a>'
    if making:
        more = f'<span id="qBtns"><a id="qHowBtn" href="{making[0]}" title="{making[1]}">How it works</a> {more}</span>'
    # (both stay in the page, hidden: the user, "we can leave the # links there and just make them hidden"; the pilots
    # line stays shown: "we lost the list of pilots connected to the game...yellow list")
    hide = " hidden" if making else ""
    middle = (f'\n    <div id="qPilots"></div>\n    <p id="qLinks"{hide}>{links}</p>'
              f'\n    <p class="hint" id="qHow"{hide}>{p["how"]}</p>')

    low = ""
    if p.get("low"):
        low = ('\n      <label id="qLowLabel" title="Shadows 486 and no debris, for a slower computer: a crowded fight stays '
               'smooth (the picture keeps its size). It can be switched in flight; a host on it also brings fewer of '
               'Hard\'s extra enemies">'
               '<input type="checkbox" id="qLow"> Low detail</label>')
    hard = ""
    if p.get("hard"):
        hard = ('\n      <label id="qHardLabel" title="More enemies for more pilots: the level\'s reinforcements as many times as '
                'often, and as many at once, as there are pilots flying together (a slower game on a slower computer). '
                'Unticked: the game\'s own number, as for one pilot. Picked before the launch; the word of the room\'s lowest '
                'seat counts"><input type="checkbox" id="qHard"> Hard</label>')
    split = ""
    if p.get("split"):
        split = ('\n      <span id="qSplitGroup"><button type="button" class="secondary" id="qSplit" disabled title="Two pilots at '
                 'this computer, side by side in one game, in a room others can join (as Play): the left pilot on the '
                 'game\'s own keys (Y also burns, = and - speed), the right pilot on the mouse or on W A S D (Q E roll, '
                 'Shift fires, Tab burns, T G speed, R next weapon). A second controller flies the right pilot">Play split '
                 'screen</button><button type="button" class="secondary" id="qSplitMore" disabled aria-haspopup="menu" '
                 'aria-expanded="false" title="More ways to play split screen">&#9662;</button>'
                 '<span id="qSplitMenu" role="menu" hidden><button type="button" class="secondary" id="qSplitOffline" '
                 'role="menuitem" title="The two of you alone: a room nobody else can join">Play split screen offline'
                 '</button></span></span>'
                 '\n      <label id="qP2Label" title="How the right pilot flies">Right pilot: <select id="qP2">'
                 '<option value="mouse">mouse</option><option value="keys">W A S D or a 2nd controller</option></select></label>'
                 '\n      <label id="qSpaceLabel" title="Which pilot Space fires for (the left pilot also fires with Enter, keypad 0 '
                 'or right Ctrl; the right pilot with left Ctrl)">Space fires: <select id="qSpace"><option value="left">left pilot'
                 '</option><option value="right">right pilot</option></select></label>')
    drop = ""
    if p["full"]:
        drop = f"""
    <div id="qDrop" title="Only {html.escape(p['short'])}'s files: nothing is uploaded, the files stay in this browser">
      <span>{p['full']}</span>
      <button type="button" class="secondary" id="qChoose">Choose file&hellip;</button>
    </div>"""
    return f"""
  <section id="quick">
    <header id="qTop">
      <h1>{p['short']}</h1>
      <span class="sub">{p['sub']}</span>
      {more}
    </header>
    <div id="qPlayRow">
      <label for="qCallsign">Call sign <input type="text" id="qCallsign" maxlength="11" autocomplete="nickname" autocapitalize="characters" spellcheck="false"></label>
      <button type="button" id="qPlay" disabled>Play</button>{split}
      <button type="button" class="secondary" id="qNow" hidden title="Start the game now; whoever comes joins you">Start now</button>
      <button type="button" class="secondary" id="qFull" hidden>Full screen</button>{low}{hard}
    </div>
    <div id="qState" role="status">Loading&hellip;</div>{middle}
    <p class="hint" id="qKeys">{p['keys']}</p>{options}{drop}
    <p class="hint" id="qCredit">{p['credit']} <span id="qSource"></span></p>
  </section>
"""


def make(src, p, base):
    s = src
    # (every address the page and its scripts use is /dosbox/'s: a <base>, which its policy then has to allow)
    s, n = re.subn(r"base-uri 'none'", "base-uri 'self'", s)
    assert n == 1, "the page's policy changed: base-uri"
    s, n = re.subn(r'(<meta charset="utf-8">)', r'\1\n<base href="%s">' % base, s, count=1)
    assert n == 1
    s, n = re.subn(r"<title>[^<]*</title>", f"<title>{html.escape(p['title'])}, co-op in the browser</title>", s, count=1)
    assert n == 1
    s, n = re.subn(r"</style>", STYLE + "</style>", s, count=1)
    assert n == 1
    s, n = re.subn(r"<body>", f'<body class="quick" data-quick="{p["game"]}">', s, count=1)
    assert n == 1
    s, n = re.subn(r"<main>\n", "<main>\n" + panel(p), s, count=1)
    assert n == 1
    return s


def main():
    src = open(sys.argv[1], encoding="utf-8").read()
    out, base = sys.argv[2], sys.argv[3]
    for p in PAGES:
        d = os.path.join(out, p["dir"])
        os.makedirs(d, exist_ok=True)
        with open(os.path.join(d, "index.html"), "w", encoding="utf-8") as f:
            f.write(make(src, p, base))
        print(f"{p['dir']}/index.html ({p['game']})")


if __name__ == "__main__":
    main()
