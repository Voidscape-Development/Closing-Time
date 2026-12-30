# Closing Time

An OBS Studio plugin for the graphics a broadcast puts at the end of the thing it is showing.
It adds two sources:

- **Credits Marquee** — a rolling credits sequence you design section by section, with logos,
  multi-column lists, sticky closing cards, and a configurable action that fires once the roll
  clears the screen.

- **Closing Gallery** — images and videos that stay off screen until they are cued, so a roll can
  bring a sponsor's logo or a clip up at a given credit. See [Closing Gallery](#closing-gallery).

Typefaces, panels, gradients, logos, the font bundle and the machine-wide style library are all
part of it, so one house style dresses a whole roll.

> Status: early. The source renders and the designer window is usable.
> See [ARCHITECTURE.md](ARCHITECTURE.md) for the design and the list of known limitations.

## What it does

Add a **Credits Marquee** source to a scene, open **Credits Designer**, and build the roll
out of sections. The designer's **+ Add section** gallery shows each kind of section as a small picture
of itself, and the section then answers a couple of plain questions — a heading, with a subtitle, with a logo; a list of lines, pairs or images over so many
columns — which between them cover every shape in the table below:

| Section type | What it is |
|---|---|
| Title / Header | A heading, at two default sizes |
| Title w/ Subtitle, Header w/ Subtitle | A heading with a second line under it, in a style of its own |
| Title w/ Logo, Header w/ Logo | A heading with a logo beside it, hugging the text, pinned to the edge, or bridged across to it |
| Title w/ Subtitle & Logo, Header w/ Subtitle & Logo | The same logo beside the stacked pair, centered against both lines |
| Logo Title, Logo Header | A heading that *is* an image — a wordmark, no text |
| Text to Text Bridged | `Director ······ Jane Doe` role-to-person pairs, joined by a leader of dots, dashes, diamonds, a rule, your own SVG, or plain text |
| Text List | A single column of names |
| Title and Subtitle List | Pairs stacked one over the other — a position with the name that holds it under it |
| Logo List | A single column of logos |
| Multi-List of Text | Names across a configurable number of columns |
| Title and Subtitle Multi-List | The same stacked pairs, across a configurable number of columns |
| Multi-List of Logos | Sponsor logos across a configurable number of columns |
| Stacked List, Stacked Multi-List | Entries of up to four lines, each in a style of its own — a music cue: the song, who wrote it, who performed it, whose courtesy it is used by |
| Image Card List, Image Card Multi-List | A picture with a title and a subtitle under it — a headshot over a name and a role — in one column or a grid |
| Icon List, Icon Multi-List | Lines each led by a small picture sized to the text — a platform's mark beside a handle |
| Paragraph | Running prose — a dedication, a thank-you, legal text — broken into paragraphs at blank lines, optionally justified |
| QR Code | A scannable code for a link or any text, drawn as sharp squares at any size, with an optional caption |
| Section Divider | An ornamental rule between sections, built from lanes of lines and shapes by dragging, symmetric by default |
| Spacer | A blank run, for pacing |
| Sticky Ending Block | Sections that hold still on the frame while the rest of the roll scrolls past behind them — a closing card that stays up, and can be the end of the roll |
| Group | A folder of sections: laid out together inside one box, kept on one page, shown or hidden as one |
| Side by Side | Sections next to each other, a cell each — two lists abreast, a logo beside a paragraph |
| Table | Rows in aligned columns under a header row — standings, a schedule, a cast list with roles |
| Action | A marker that runs actions when the roll reaches it — show a background source, switch a filter on, trigger a hotkey — and takes no room at all |

Any section can carry a **background** — a color, a gradient or an image, with rounded corners and
a border — behind the whole section or behind the individual things it draws. See *Backgrounds*
below.

A **stacked** list carries up to four lines per entry — `Line 1` to `Line 4`
in the entry table — drawn top to bottom in four styles of their own and held apart by the line
gap. A blank line takes no room, so a cue with no courtesy line is three lines tall, and an
entry with only its first line is a heading inside the list. A CSV with four columns imports
straight into it.

An **image card** puts a picture over a title/subtitle pair, so the caption belongs to the
picture rather than living in a second section beside it. Across a row of a grid the pictures
share a band and stand on its bottom edge, so every caption starts on the same line however
differently shaped the pictures above them are. An **icon list** sizes each entry's picture to
the capital letters of its line (Icon Size, as a multiple of the cap height), centers it on
them, and holds it the icon gap before or after the text; a row with no file is a plain line.

A **paragraph** is set from one block of text: a blank line starts a new paragraph, a single
line break stays inside one, and the space between paragraphs is a setting of its own.
*Justify* stretches every line but each paragraph's last to the full width of the section.

A **QR code** encodes whatever is typed into it — usually a link — at a choice of error
correction, and is drawn as squares rather than an image, each a whole number of pixels, so it
stays sharp in the roll and in a scaled preview. It sits on a plate (white by default, with the
standard's four squares of quiet zone) because a reader needs a margin of plain light around a
code to find it; the plate can be recolored or made transparent. Text past what the largest code
can hold is cut at a character boundary rather than leaving nothing drawn. A code can be styled
too: pick a **look** — Classic, Rounded, Dots, Liquid, Soft or Diamond — or set the parts one at
a time: the squares (square, rounded, dots, diamond, or connected into flowing strokes, at 50–100 %
of their cell), the eye frames and pupils (square, rounded, circle; diamond for pupils), eye
colors of their own, a linear or radial gradient swept across the whole code, rounded plate
corners, and a **centre logo** of up to 30 % of the code's width with the squares behind it
cleared. A code with a logo is always encoded at High error correction. Every combination the
designer offers was checked to decode with ZXing (the decoder behind most Android cameras) and
WeChat's decoder; a leaf-shaped eye and a diamond eye frame were tried and left out because one or
the other of them missed it. Encoding uses Project
Nayuki's [QR Code generator](https://www.nayuki.io/page/qr-code-generator-library) (MIT),
vendored in `src/third-party/qrcodegen`.

A **title and subtitle** list is the other way to set what a bridged row sets on one line: the
position on top and the name under it, each with its own font, size, weight, color and
alignment, so the pair reads as one item. The gap inside a pair is set separately from the gap
between pairs — that difference is what groups the two lines together — and the whole list can
be flipped to put the name on top instead without retyping anything. Leave one of the two blank
and the entry takes only the height of the line you did fill in, which is how a heading sits in
the middle of a list. Import a spreadsheet of roles and names straight into either shape.

The **w/ Subtitle** headings are that same pair as a single heading rather than a list — a film
title over its tagline, a section head over the line explaining it, a name under `Directed by`.
Everything the list offers applies: two independent styles, the gap inside the pair, and the
flip that puts the smaller line on top without retyping either field. Leave the subtitle blank
and the section is exactly a plain Title again, to the pixel. The logo variants put a logo
beside the whole pair — centered against both lines together, not just the title — and can hug
it, sit against the section edge, or bridge across to it, with the leader running along the
baseline of whichever line ends up on top.

Either side of a bridged row can carry a **subtitle** of its own — a note under the role on the
left, a company under the name on the right — each in a style of its own, and drawn only where you
put something. The leader stays on the top line of the row, so adding one leaves it where it was.

In a bridged row the **bridge** joining the two texts is drawn from artwork rather than from
characters, so a leader is a real shape at a thickness you set instead of whatever full stops
your font happens to draw: pick dots, dashes, diamonds, a line or a double rule, or point it at
an SVG of your own. It picks up the section's own color, gradient, outline and shadow, so it
belongs to the row rather than sitting on it, and it can be lifted off the baseline to run a
rule through the middle of the text. Plain text is still one of the styles, for when a word —
`and`, `with` — is what belongs in the gap, and so is nothing at all, for two columns held apart
by a plain gap you set the width of.

Bridged rows are fully placeable on top of that: the bridge can be drawn once, repeated, or
spread to span whatever gap the two texts leave; the columns can be fixed (so the leader starts
at the same place on every row) or sized to the text (so the row reaches both edges); a short
row can hug either edge or sit centered; and a row with only one side filled in can run its
leader out to the far edge, for a heading inside an otherwise bridged list.

A **section divider** is the ornamental rule that separates one part of a roll from the next,
and it is *composed* rather than picked from a list of finished pictures. Start from one of twenty
finished designs, then shape it by dragging.

A divider is a row of parts along a line. Some parts are **lines** that stretch to fill the room —
plain, double, tapered, dotted, dashed, diamond-chained, ticked, empty space, or an SVG of your own
— and the rest are drawn once at their own size: **shapes** (arrowheads, spearpoints, teardrops,
scrolled ends, deco steps, chevrons, diamonds, stars, dots, hearts, scrolls, filigree curls, deco
interlocks, and circles, squares, triangles, pentagons, hexagons and octagons filled or outlined),
a **word** set in the section's own font, or an **image**. Lines share out the room by weight, so
where a shape sits is simply how much line is either side of it: `CHAPTER ONE` leading a rule,
diamonds at the thirds, an arrow that flies one way.

Dividers are **symmetric** by default: you design the left half and the right half is its
reflection, with the last part sitting on the center line. Turn symmetry off to lay out the whole
row yourself.

A divider can have several **lanes**, stacked one above another, each its own line with its own
rule, thickness, length and parts — a hairline over a heavy rule over a run of dots — and one
ornament can break all of them at once. Any part can be drawn in a color of its own, turned, flipped,
nudged above or below the line, run under its neighbours so the figure reads as one piece, or marked
to be left out when the divider is too narrow for it. Every shape knows its own proportion to the
line it sits on, so an arrowhead stays an arrowhead when a lane is made heavier.

A divider can also **draw itself on** as it scrolls into frame — growing from its center, or drawn
from the left or the right — and the moment and length of the sweep are set by where it is on the
frame, so it looks the same at any scroll speed. Any divider you build can be **saved to your
library** and picked again in any roll on the machine.

In the editor, a live preview sits over a palette of every part. Drag a part onto a lane to add it,
drag it along the lane to reorder, drag a line's edge to give it more of the room, and drag a part
back onto the palette to remove it.

Because the artwork is a stencil rather than a picture, a divider takes the section's own fill:
the gold sweep on your titles runs across the whole divider as one figure rather than
restarting at every diamond, and it carries the same outline and shadow. Its artwork can also
be inked separately from a word in its middle, the same way a bridge can be inked apart from
the names either side of it.

Each section carries its own font family, size, weight, color, alignment and line spacing,
plus padding and side margins. It can also be **nudged sideways** — everything the section draws
slides left or right together, keeping the arrangement inside it, which is how a heading sits
deliberately off center where a margin can only ever inset both edges at once. Within a list,
individual entries can be **tabbed in** by a step you set once for the list: a department over the
names under it, a sub-heading inside a run, or an entry hung back the other way. Text can be filled with a flat color or with a **linear or
radial gradient** of as many color stops as you like — a gold sweep down a title, a fade
across a name — and can carry an **outline** and a soft or hard **drop shadow**, which is
what keeps white credits legible over bright footage. The gradient runs across each block of
text rather than across the whole roll, so every name in a list gets the same sweep instead
of a different slice of one long one, and an outline or shadow never moves anything: it
paints outside the text without changing where a line sits or how long the roll runs.

**Backgrounds** put a panel behind a section — a flat color, a linear or radial gradient, or an
image fitted by cover, contain, stretch or tile — with a corner radius on each of its four corners
and an optional border. A panel can sit behind the whole section or behind the individual things it
draws: the title, the subtitle, each logo, each row of a list, the leader joining a bridged row, or
a divider's artwork. A card behind a wordmark, a band running the full width of the frame behind a
header, a rounded chip behind a name. Give a list a panel for its rows and a second one for every
*other* row and it stripes; leave that alternate empty and every other row is bare instead.

The room inside a panel is the padding the section already has, and the **outset** is what takes it
further out — per side, so a band can run to one edge of the frame and stop short of the other. A
panel is painted, never laid out: switching one on, at any size, cannot move a section, change the
height of the roll or alter how long it runs, which means a roll can be given cards and bands after
it has been timed. Panels save as named presets and publish to the same machine-wide library the
text styles do, in a collection of their own — so a background called `Card` and a heading style
called `Card` are two different things.

Any style can instead be saved as a named **preset**: bind
every header to one and editing it once restyles all of them. Presets can also be published to a
**style library** shared by every roll on the machine — every source, every scene collection,
every profile — and a roll bound to one follows it, so editing the house style once restyles all
of them everywhere. The link is live: a preset edited in another OBS window shows up in the
preview as it is typed. A roll carries its own copy of every style it uses as well, so a scene
collection opened on a machine without the library still renders the way it was saved rather than
unstyled, and editing a shared style from a roll asks whether you mean *this roll* or *all of
them*. Renaming a shared style takes every roll bound to it along — the ones open at the time, and
the scene collections that were not, when they next load. Sections reorder by dragging, edits are undoable (Ctrl+Z), and lists can be typed in directly,
pasted from a spreadsheet (Ctrl+V into the entry table), or imported from a CSV/TSV file with a
column-mapping step.

**Fonts travel with the roll.** A style names a font by family, and a family name means nothing on
a machine that does not have that font — so the roll carries the font files themselves, inside the
scene collection, and renders the same wherever the collection is opened. **Fonts...** in the
designer lists every family the roll is set in and where each one stands; for a font that cannot be
carried, because its license says so or because it is not a file at all, you name the installed
family that stands in for it, and that choice renders the same everywhere rather than leaving each
machine to pick. Anything still unaccounted for is called out under the preview and in the OBS log
rather than quietly substituted. Carrying font files is redistributing them, so the switch can be
turned off per roll and the window says so where the switch is.

**Logos can move.** Any slot that takes a logo — a heading's, a wordmark, a cell in a sponsor
grid, an image in a divider — takes an animated GIF, APNG or animated WebP.
Video files are not logos and are not played. Each one sets whether it loops or plays
once, whether it starts with the roll or when it scrolls into frame, and how fast it runs against
the artwork's own timing. Animations move with the roll rather than with the clock, so a paused
roll is a still frame, and they carry the section's drop shadow like any other logo — from the
first frame by default, or recomputed per frame for artwork that changes shape. The designer's
preview shows the first frame until you press **Play animations**, so the pane holds still while
a roll is being written. Artwork is decoded whole and up front, which puts a ceiling on it: past
30 seconds a logo plays only its first 30, and the designer says so.

A **sticky ending block** is a run of sections that stops scrolling. It travels up the frame like
any other part of the roll, and when it reaches the place you pinned it to, it stays there while
the rest of the credits carries on past behind it. In the designer's section list a block's contents are drawn as
branches off it, with a count of what it holds and an arrow that folds them away while you work on
the rest of the roll. You pick which part of the block is pinned —
its top edge, its middle, its bottom — and where down the frame that lands, so "centered in the
frame" and "top edge a third of the way down" are both one setting rather than a number to work
out. It can hold for a set time or until something else stops the roll, and when the hold ends it
either stays put and ends the roll, carries on up and off the top, does both at once, or leaves and
ends nothing at all. Give it a background and the credits running past underneath will not read
through its lettering — the same panel every other section carries, so a closing card can have
rounded corners and a border on it.

A block does not have to arrive with the roll. Set it to show **after the roll has left the
screen** and it stays out of sight while the credits go by, then fades up in place once the last of
them has gone off the top — a beat of empty frame, and then the card. Pair that with a first block
set to leave and do nothing and you get one card after another: a thank-you that holds, moves off,
and a "we'll be back" that fades up behind it.

It holds whole sections, so a closing card is a title, a divider and a logo the way anything else
is; drag them under the block in the section list and they are inside it. Nothing above or below
moves for it, and you can have as many as you like — the same mechanism gives you a chapter
heading that holds while the section under it scrolls by.

An **Action section** is a cue rather than content. Put one between two sections and, when it
crosses a line you pick on the frame — the bottom edge as it comes into view, the middle, the top
as it leaves — it runs a list of actions: show, hide or toggle a source (in one scene or all of
them), enable, disable or toggle a filter, switch scene, trigger a hotkey, stop an output, or
anything else the ending action can do. Each action has its own delay, so one marker can bring a
background up and fade a filter in two seconds later. It takes no height and draws nothing, so
adding one to a finished roll moves nothing and does not change how long the roll runs; the
designer's preview shows each one as a labeled line. Put one inside a sticky block and it travels
with the card — one at the card's pin fires as the card settles. When the roll restarts, loops or
is reset, the filters and sources the actions changed are put back the way they were, so every
pass starts from the same place.

The source properties cover canvas size, background color, scroll speed, lead-in and
lead-out padding, start behavior, looping, and the ending action.

## Playback

- Starts automatically when the source becomes visible (optional), after an optional delay.
- Per-source hotkeys for **start/resume**, **pause**, and **restart**.
- Optional looping, which wraps seamlessly.
- Lead-in and lead-out padding so the roll eases on and fully clears the frame.
- **Fit to a length**: give the roll a running time (say 1:30, to match the music) instead of a
  speed, and the scroll speed is worked out so it finishes exactly then. Cards' holds and fades are
  counted; the start delay comes before it; a loop is fitted one pass at a time. If the time can't be
  met — the cards' own holds already take longer — the roll plays as close as it can and the
  designer says so.
- **Edge fade**: fade the roll out over a set number of pixels at the top and bottom of the frame
  instead of cutting it off there. A sticky card fades with the roll while it travels and stays at
  full strength once it is pinned.
- **Pages**: play the roll as pages instead of scrolling it. The roll is cut into pages that fit the
  frame (between a top and bottom margin), with a **Page Break** section to start a new page by hand;
  each page holds for a set time and gives way to the next by a cut, a fade through empty, a
  crossfade, or a slide up. Pages sit at the top, middle or bottom of the frame. Fit to a length works
  here too, by setting the hold. Action sections fire as their page comes in, cards are shown in place
  on their page, and looping goes back to page one. The designer marks where each page starts.
- Driven over **obs-websocket** too, when it is installed: the vendor `closing-time` takes
  `Start`, `Pause`, `Resume`, `Restart` and `GetState` requests with a `sourceName`, and emits a
  `RollFinished` event — so a Stream Deck or a show-control system can run the roll and know when it
  is over.

- Fit to a length can follow a **media source** instead of a number: pick the music or the video the
  credits run over and the roll ends when it does.

### Text that fills itself in

A roll's text is read for a little markup (switch it off per roll under **Roll → Variables and
markup**; a roll made before this existed starts with it off):

- `{name}` is replaced by a **variable**. OBS supplies `{year}`, `{month}`, `{day}`, `{weekday}`,
  `{date}`, `{time}`, `{scene}`, `{profile}`, `{collection}` and `{source}`; add your own in the same
  window, or set them while OBS runs with the `SetVariable` request (`sourceName`, `name`, `value`)
  of the `closing-time` obs-websocket vendor — `GetVariables` reads them back. A change is drawn
  without restarting the roll.
- `*italic*`, `**bold**`, and `{icon:name}` for one of the **built-in icons** set in the line. A
  backslash keeps a brace or an asterisk as typed.
- A section can be shown **only when it has content**, or only when a variable is set or empty — so a
  "Supporters" heading in a group with an empty list is simply not in tonight's roll.

The **icon pack** — some forty platform marks (Twitch, YouTube, Discord, Bluesky, Ko-fi, Patreon…)
and forty general symbols — is also offered wherever a roll takes a picture: the **Icon…** button
beside a logo field or an Icon List's entries. An icon is drawn in the color, gradient, outline and
shadow of the text beside it.

Lists can **sort** themselves (by text, surname or second text), **leave out repeated rows** and
**balance** their columns. A list can also be **bound to a source** — a CSV file, an address, or a
Google Sheet anyone with the link can view: **Re-sync** reads it again, **Read again each time the
roll starts** does that for you in the background, and the `RefreshLists` websocket request does
it on demand. Set a list's source to `feed:name` and a bot can push its rows while you are live
with the `SetList` request (`sourceName`, `feed`, `rows` as CSV text, optional `append`) — tonight's
subscribers, say. New rows are drawn without restarting the roll, and the roll keeps the last rows
it was given, so it never waits on the network. A text style has **letter spacing**, a **case**
(uppercase, small caps…) and **shrink to fit**, which sets a long name smaller instead of wrapping it.

The designer shows how long the roll runs, counting a closing card's hold, and clicking a
section in its preview selects it. Its preview can also **play the roll** at its real speed —
sticky cards pinning and holding, logos animating — with a scrubber that marks every Action, and
can zoom to 100% to check text at the size it goes to air.

### Working in the designer

- **Sections list.** Each row has a badge for its kind, a line of detail ("Bridged · 6 rows"), and
  an eye to hide or show it. Spacers and Actions are drawn as thin markers. Filter the list with
  Ctrl+F; right-click a row for everything that can be done to it.
- **Adding and naming.** Ctrl+N or **+ Add section** opens the gallery; the new row opens for
  renaming in place. Enter keeps the name it gives itself, and Escape keeps the section.
- **Removing.** A removed section goes at once, with an **Undo** in the toast that appears.
- **Saving.** Apply (Ctrl+S) sends changes to the source; Done (Ctrl+Enter) sends them and closes.
  Closing with changes not yet applied asks whether to save them.
- **Changed settings.** A dot on the Layout, Style or Background tab means something there differs
  from a new section of that type.
- **Starting points.** The **Roll** menu holds Fonts, the Style Library, import and export, and a
  templates to start a roll from: stream, film, event, podcast, tournament and a simple list.

| Key | Does |
|---|---|
| Ctrl+N | Add section |
| F2 / double-click | Rename |
| Ctrl+D | Duplicate |
| Delete | Remove (with undo toast) |
| H | Hide or show in the roll |
| Alt+↑ / Alt+↓ | Move section |
| Ctrl+1 … Ctrl+4 | Content / Layout / Style / Background |
| Ctrl+F | Filter sections |
| Space | Play or pause the preview (from the list or preview) |
| Ctrl+S / Ctrl+Enter | Apply / Done |

## Ending actions

When the roll is over — the last pixel clears the top of the canvas, or a closing card's release
says so — Closing Time can:

- switch scene, stop recording, stop streaming, stop the virtual camera, hide itself
  (everywhere it appears, nested scenes and groups included), or restart the roll;
- show, hide or toggle another source, in one scene or in every scene that holds it;
- trigger any existing OBS hotkey by name;
- cue a [Closing Gallery](#closing-gallery);
- enable, disable or toggle a filter on any source — handy for kicking off a stinger or a
  fade to black;
- with an optional delay before it fires.

A roll that needs to do more than one thing at its end lists the rest under **Roll → More ending
actions** in the designer, each with a delay of its own.

Regardless of the action chosen, the source emits a `credits_finished` signal, and a global
`closing_time_finished` signal fires too, so scripts and other plugins can react. Looping
and ending actions are mutually exclusive — a looping roll never ends.

## Closing Gallery

Add a **Closing Gallery** source, list its images and videos (a directory adds everything in it,
in name order), and place it in the scene wherever the pictures should appear. It shows nothing
until it is cued:

- from a roll: an **Action** section with **Cue A Closing Gallery** — *show an item* (picked from
  the gallery's list), *show the next item*, or *clear the gallery* — fired when the marker crosses
  its line, like any other action. The ending action can cue it too;
- from the **Show Next Gallery Item** and **Clear Gallery** hotkeys, or the buttons of the same
  name in its properties;
- from a script or obs-websocket, through the source's procs: `show(path, end, seconds)`,
  `next(end, seconds)` and `clear(cut)`.

| Setting | What it does |
|---|---|
| **After an item comes in** | *Hold it until the next cue*, or *Fade it out after a time*. This is the gallery's default; each cue can keep it or ask for the other one, with a time of its own. |
| **Fade out after** | How long an image stays up before it fades out by itself. A video that fades out plays through once and fades at its end instead. |
| **A held video, at its end** | Stays on its last frame, loops, or fades out. |
| **Show / Hide transition** | Cut, Fade, or any transition set up in the **Scene Transitions** dock; the gallery plays its own copy and follows edits made to it. Show brings an item in (over the one before it, if there is one); Hide takes the gallery to nothing. |
| **Width / Height / Scale items** | The gallery's size, and how items of another size are fitted into it. |

A video's sound comes through the gallery's own fader in the **Audio Mixer**, faded in and out with
the picture; a video replaced by another crossfades into it. When a roll restarts, loops or is reset, a gallery it cued is emptied again.

## Building

Requires CMake 3.28+, a C++20 compiler, Qt 6 (Core, Gui, Widgets and Svg — Svg is what draws
the bridge and divider artwork), and the OBS Studio sources/dependencies. The plugin needs both
`ENABLE_QT` and `ENABLE_FRONTEND_API`, which are on by default.

```bash
cmake --preset ubuntu-x86_64      # or windows-x64 / macos
cmake --build --preset ubuntu-x86_64
```

See the [OBS plugin template wiki](https://github.com/obsproject/obs-plugintemplate/wiki)
for platform-specific build setup; this project keeps the template's CMake layout and CI
workflows unchanged.

## License

GPL-2.0-or-later. See [LICENSE](LICENSE).

The built-in icons are from [Simple Icons](https://simpleicons.org) (CC0 1.0) and
[Bootstrap Icons](https://icons.getbootstrap.com) (MIT); see [src/icons/README.md](src/icons/README.md).
Brand marks are trademarks of their owners.
