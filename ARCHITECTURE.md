# Closing Time — Architecture

How the plugin is put together, why it is put together that way, and what is deliberately
left for later. Read this before changing the render path or the persistence format.

## What it is

Two OBS source types: the roll, and a gallery the roll can cue (see *Closing Gallery*).

**Credits Marquee** (`closing_time_credits`) scrolls a designed credit roll up the canvas and fires
a configurable action when the roll clears the frame. It is authored in a designer window of its
own; the canvas lives in the normal OBS properties dialog, along with playback and the ending
action.

Everything below the layout — `TextStyle`, `BackgroundPanel`, `GradientSpec`, `LogoRef` and its
cache, the font bundle, the machine-wide style library — is written as its own piece rather than as
part of the roll, so a second source that wanted a house style could be given one without the roll
growing a second personality.

## Decisions taken up front

| Question | Choice |
|---|---|
| Rendering | Qt/QPainter rasterizes a picture per section on a dedicated thread, on demand and cached by content; the GPU composites them, positioned by a timeline |
| Persistence | The document lives in the source's `obs_data` settings, so it saves with the scene collection |
| Ending actions | Built-in actions, named-hotkey trigger, filter toggle, and a signal/frontend event — all four |
| Logo variants | "… w/ Logo" = text **with a logo beside it**; "Logo …" = the heading **is** an image, no text |
| Playback | Starts on source visibility, plus start/pause/restart hotkeys, an optional loop, lead-in/lead-out padding, and a manual mode that parks the roll at a position instead of scrolling it |
| Import | Delimited files (CSV/TSV) with a preview and per-column field mapping |
| Style reuse | Named presets on the document; sections bind by name and fall back to their own style |
| Shared styles | One machine-wide library file; a document's preset may *link* to it, keeping a copy as the fallback |
| Animated logos | The picture they sit in leaves a hole and the artwork is drawn over it as its own quad, per frame -- in a section or in a sticky block |
| Playback | Where everything is comes from a timeline built once per layout: a pure function of roll time |
| Color | Premultiplied pictures, blended in linear light; the source is sRGB-aware |
| Remote control | An obs-websocket vendor, `closing-time`, with start/pause/resume/restart/state requests and a finished event |
| Missing fonts | The roll carries its own font files inside the scene collection, with a recorded stand-in for the ones it cannot carry |

Rendering with QPainter rather than native libobs text sources buys exact WYSIWYG parity
between the designer preview and the video output, real text layout (wrapping, alignment,
line spacing, multi-column flow), and a per-frame cost of nothing more than a few textured
quads. What a picture cannot do is move inside itself, so anything that animates is drawn over
the picture it sits in rather than painted into it -- see *Animated logos* below.

The roll used to be one tall picture, rasterized whole on every edit and held whole on the GPU. It
is now a picture per section, each cached by what it shows; `docs/design/layered-renderer.md`
records why, with the measurements that decided it.

## Layout of the source tree

```
src/
  plugin-main.cpp          module entry; registers the source and the global signal
  model/
    CreditsModel.{hpp,cpp} TextStyle, StylePreset, LogoRef, Entry, Section, Document + obs_data (de)serialization
    Schema.hpp             Field<T>: a struct's plain fields described once, for saving, loading and the editor
    Background.{hpp,cpp}   BackgroundPanel, the slots a section holds them in, and BackgroundPreset
    Gradient.{hpp,cpp}     GradientSpec and its stops, shared by a text fill and a panel alike
    BridgeArt.{hpp,cpp}    the table of bridge types and the SVG tile each one is drawn from
    DividerArt.{hpp,cpp}   the table of divider shapes, and which of the three slots each serves
    Divider.cpp            a divider's lanes and elements: saving, loading, reflecting, migrating
    DividerDesigns.{hpp,cpp} finished dividers to start from, and which one a section still draws
    EndingAction.{hpp,cpp} ending-action config and execution
    StyleLibrary.{hpp,cpp} the machine-wide style library file, and reading it into a document
    FontBundle.{hpp,cpp}   the font files a document carries, and collecting them off the machine
  render/
    RenderThread.{hpp,cpp} the shared rasterization thread, with a live lane ahead of the rest
    AnimatedLogo.{hpp,cpp} decoding animated artwork with Qt, and frame timing
    RollRenderer.{hpp,cpp} LogoCache, layout into layers and pieces, content keys, per-piece rasterization
    RollTimeline.{hpp,cpp} where everything is as a pure function of roll time
    RollCompositor.{hpp,cpp} what is drawn where for one view, as a draw list; RasterCache
    ChunkPipeline.{hpp,cpp} a consumer's wanted chunks, drawn most urgent first
    FileDependencies.{hpp,cpp} the files a picture was drawn from, as they were
    BackgroundPainter.{hpp,cpp} a panel's path, its fills and its border; the one gradient mapping
    SvgArt.{hpp,cpp}       the SVG tile cache, and painting a silhouette through a TextStyle's ink
    BridgeArtRenderer.{hpp,cpp} bridge tiling, on top of SvgArt
    DividerArtRenderer.{hpp,cpp} divider part sizing and arm tiling, on top of SvgArt
    ImageEffects.{hpp,cpp} box blur and tinting, shared by both shadow paths
    Icons.{hpp,cpp}        the built-in icon pack (src/icons, compiled in as a Qt resource)
    FontResolution.{hpp,cpp} registering a document's fonts, standing in for the rest, reporting what is left
  source/
    CreditsSource.{hpp,cpp} obs_source_info: playback, picture residency, draw, hotkeys, properties
    GallerySource.{hpp,cpp} the Closing Gallery: cued images and videos behind two transitions
    RollControl.{hpp,cpp}   the obs-websocket vendor
  third-party/
    obs-websocket-api.h     obs-websocket's vendor API, as published
  ui/
    DesignerDialog.{hpp,cpp} three-pane designer window: toolbar, section outline, preview transport
    DesignerWidgets.{hpp,cpp} the designer's small parts: type badges, switch, chips, segmented control,
                             undo toast, spacing diagram, timeline scrubber, remembered fold state
    AddSectionGallery.{hpp,cpp} the add-section picker: every type as a sketch of itself
    SectionTreeModel.{hpp,cpp} the document's sections as a tree model: paths, moves and drops
    SectionEditor.{hpp,cpp}  per-section editor + StyleEditor
    BackgroundControls.{hpp,cpp} BackgroundEditor: one panel's fill, shape, edge and preset
    StyleControls.{hpp,cpp}  color button, gradient stop editor and its swatch
    ToolButtons.{hpp,cpp}    the compact button shapes a list's controls are built from
    PreviewWidget.{hpp,cpp}  the roll end to end at the pane's scale, through the shared compositor
    CsvImportDialog.{hpp,cpp} file picker, preview, column mapping
    StyleLibraryDialog.{hpp,cpp} the two-list manager: this roll's presets, and the machine's, for either kind
    FontDialog.{hpp,cpp}     what this roll carries, and what stands in for what it cannot
    FontPickerDialog.{hpp,cpp} picking a family and one of its faces, with no size in it
  util/
    CsvParser.{hpp,cpp}     RFC 4180 parser and delimiter guessing
    ListSource.{hpp,cpp}    reads a bound list's rows from a file or a link (Qt Network; plugin only)
    FontFiles.{hpp,cpp}     which file on this machine a font family came out of
```

The dependency direction is strictly `ui → render → model` and `source → render → model`.
Nothing in `model/` or `render/` knows the UI exists, which is what lets the same renderer
serve both the designer preview and the video output.

## Data model

A `Document` is a canvas (`width`, `height`, `background`), playback settings
(`scrollSpeed`, `leadIn`, `leadOut`, `loop`, `startOnShow`, `startDelay`, `manualScroll`,
`scrollPosition`), an `EndingActionConfig`, a list of `StylePreset`s, and an ordered list of
`Section`s.

`Section` is a single struct rather than a class hierarchy, and what it is is its **shape**
(`SectionShape`): a `kind` -- heading, list, bridged rows, paragraph, table, QR code, divider,
spacer, sticky block, group, row, action, page break -- and the few switches a kind has: a heading
is a title or a header, with or without a subtitle, with a logo beside it or a logo alone; a list
holds one of six things (`SectionListContent`) over one column or several. What a section uses
(`usesText/Logos/Entries/Columns/Subtitles/SecondaryText`) is computed from the shape instead of
tabulated per type, and those answers drive the renderer, the editor's rows and the import dialog.

`SectionType` is the *name* of a shape: the gallery's presets, the id a section is saved under and
the default styling it starts with. `shapeOf` and `typeOf` go between the two, a switch that means
nothing for a kind is ignored (`SectionShape::operator==` compares what the shape draws), and a
test holds every type to `typeOf(shapeOf(t)) == t`. One struct keeps serialization trivial and
makes changing a section's shape in the designer non-destructive: nothing is thrown away, the
unused fields simply stop being read.

The plain fields of a section are described once, in `sectionFields()` (`model/Schema.hpp`): each
`Field<Section>` knows its key, how to save, load and reset itself, its range or choices, and --
`when(...)` -- which sections have a use for it. `Section::save`/`load` are a loop over that table
plus the handful of parts that are not plain (styles that seed one another, entries, children), and
the editor binds its ordinary rows to fields by key (see *Designer window*). A new setting is a
member, a line in the table and, for a row in the editor, one more line there.

### Section types

| Type | Content | Notes |
|---|---|---|
| `Title`, `Header` | one text block | differ only in default size/padding |
| `TitleWithSubtitle`, `HeaderWithSubtitle` | `text` over `secondaryText` | the list's stacked pair as a single heading; see below |
| `TitleWithLogo`, `HeaderWithLogo` | text + a logo beside it | `logoSide` picks the side, `logoPlacement` how the two relate; see below |
| `TitleWithSubtitleAndLogo`, `HeaderWithSubtitleAndLogo` | the stacked pair + a logo beside it | the same logo row, with a pair in the text column instead of a line |
| `LogoTitle`, `LogoHeader` | a logo, no text | for wordmarks used as the heading itself |
| `Bridged` | entry list of left/right pairs | joined by `bridge`, e.g. `Director . . . . . . Jane Doe`; see below |
| `TextList` | entry list, one column | |
| `TitleSubtitleList` | entry list of stacked text pairs | e.g. a position over the name that holds it; see below |
| `LogoList` | entry list of logos, one column | |
| `MultiTextList`, `MultiLogoList`, `MultiTitleSubtitleList` | entry list over `columns` columns | `fillAcross` picks row-major vs column-major |
| `SectionDivider` | no entries; lanes of lines and pieces of its own | an ornamental rule, symmetric by default; see below |
| `Spacer` | nothing | a blank run of `spacerHeight` px |
| `StickyBlock` | `children`: whole sections of its own | pins to the canvas while the roll runs past behind it; see below |
| `Group` | `children` | lays them out one under the next inside its own box; see *Containers* |
| `Row` ("Side by Side") | `children` | one cell each, side by side; see *Containers* |
| `Table` | entries, read as cells under `tableColumns` | the four texts are the first four cells, `Entry::extra` the rest |
| `Action` | `actions`: a list of actions, and `actionLine` | a marker with no height that runs its actions when it crosses a line on the canvas; see *Action sections* |

### Logo rows

`TitleWithLogo` and `HeaderWithLogo` place a logo against a line of text — and
`TitleWithSubtitleAndLogo` and `HeaderWithSubtitleAndLogo` against a stacked pair, through the
same branch. **`logoPlacement`** decides what "against" means:

| | |
|---|---|
| `Edge` | the logo is pinned to the section edge and the text is handed everything left over |
| `Hug` | logo, gap and text are measured as one group and placed as one |
| `Bridged` | the logo caps one end and the text the other, with the bridge running between |

`Edge` came first and has a trap in it that is worth naming, because it looks like a bug and
is really a layout consequence: the text is given the *entire* remaining column and then
aligns inside it, so a centered title ends up halfway across the frame from its own logo.
`logoGap` cannot pull them together, because under `Edge` it only ever sets the minimum
distance between two columns, never the distance drawn. `Hug` is the fix — measuring the
pair together and placing the group is what makes the gap the real separation — and it is
what `Section::makeDefault` now hands out. `Edge` remains the *load-time* fallback, so
documents written before the setting existed keep the layout they were built against.

A `Hug` group is placed by **`sectionAlign`**, not by the style's own alignment. `Edge` and
`Bridged` both consume the whole section box — the logo is pinned to one of its edges and the
text runs to the other — so the box, and with it the section's placement, is what decides where
they land. A `Hug` group is narrower than its box by construction, and aligning it by the text
left the one setting named after placing a section unable to move it: a header placed hard left
sat centered in that left-hand box because its title happened to be centered, which reads as the
placement being ignored rather than as two settings interacting. The style's alignment keeps its
own job inside the text column, which is where a wrapped or multi-line title needs it.

The four shapes differ in **what goes in the text column and in nothing else**, which is why
they share one layout branch rather than a second copy of the placement: `placeLogoRow` is
handed the width the column wants and whether there is anything in it, and a pair hands over
the wider of its two lines. The logo is centered against the whole block, so a subtitle makes
the row taller and moves the logo down with it rather than leaving it level with the title and
the pair hanging off the bottom. A single-line type is just the pair with an empty subtitle —
which the stack already draws as one line at one height, taking no gap with it — so the plain
shapes go through the same call and come out exactly where they always did.

`Bridged` reuses the Bridged section's machinery outright: `bridgeType`, `bridge` and
`bridgeFill` mean exactly what they mean there, and the leader is hung off the text's own
baseline, so it lands on the line the words sit on whatever it is drawn from. With a pair it is
the baseline of whichever line ends up **on top** — the title ordinarily, the subtitle when the
stack is flipped, and whichever one is actually filled in when only one is — so adding a
subtitle under a bridged heading leaves the leader exactly where it was. `bridgeSizing`,
`bridgeSplit` and `bridgeRowAlign` stay out of it — they describe two *texts* sharing a row,
which is not the shape of this one. Here `logoGap` becomes padding at each end of the span,
so the leader touches neither the logo nor the text.

One consequence of a pair is worth naming, because it looks like the `Edge` trap and is not one.
A single line's column *is* that line, so `logoGap` is the distance drawn to the words whatever
the style's alignment says. A pair's column is sized by the **wider** of its two lines, and the
narrower one is then placed inside it by its own alignment — so a centered title over a longer
subtitle sits further from the logo than `logoGap` asks, measured to the *title*, while the block
as a whole still clears the logo by exactly that gap. That is the documented rule (each line
aligned by its own style) doing its job rather than the gap being ignored: the block has to clear
its widest line, and pointing the two lines at the logo — `Left` with the logo on the left —
closes the distance to precisely what a single line gets. The alternative, a placement that
overrides the style's alignment, was rejected: it would buy the invariant by taking away a centered
title over a wider strapline, which is a layout people actually want.

### Bridged rows

A bridged row is three parts — left text, bridge, right text — and three settings decide what
the bridge is made of and how the width is carved up between them.

**`bridgeType`** is what the bridge is drawn from. `Text` is the original — a string set in the
section's font — and every other type is **vector art**: a small SVG tile laid across the gap.
See *Bridge artwork* below. `None` draws nothing at all: two columns of text with plain
space between them is a layout people ask for, and expressing it as an empty bridge leaves every
other setting on the row meaning exactly what it meant. It costs one number, `bridgeMinGap`,
because an empty bridge has no natural width of its own to keep the two texts off each other with
under `Natural` sizing — and it is always laid out as `Fixed`, through `effectiveBridgeFill`,
since three ways of filling a gap with nothing differ only in how the text columns come out. The
designer hides the fill row to match: a control named after something visible must not be doing
something invisible.

**`bridgeFill`** is what the bridge does with a gap wider than one copy of itself:

| | |
|---|---|
| `Fixed` | drawn once at its natural width |
| `Repeat` | tiled as many *whole* times as fit, centered in the gap |
| `Stretch` | spread across the gap, so the run meets both ends of it exactly |

`Repeat` deliberately refuses a partial copy: cutting a leader mid-glyph — or mid-dot — reads
as damage once the bridge is a word rather than a run of full stops. The cost is up to one unit
of slack, so a short unit is what makes it look tight. `Stretch` closes that gap: for text it
divides the shortfall by the full character count rather than the gaps between characters,
which lands the run's advance on the gap exactly instead of overshooting it by one gap; for art
it widens the space between whole tiles rather than distorting them.

**`bridgeSizing`** is how the two text columns are measured:

| | |
|---|---|
| `Split` | the left column is `bridgeSplit` of the shared space, so the bridge starts at the same x on every row — a tab stop. Long text wraps inside the column. |
| `Natural` | each side takes only what its own text needs and the bridge absorbs the rest, so the row reaches both edges but the bridge starts wherever the text ends. |

`bridgeSplit` divides the space the two texts *share* rather than the whole width, which is
what makes `Split` + `Fixed` + `0.5` reproduce the old hard-coded 50/50 layout exactly.
With a filling bridge there is nothing to reserve, so the same number reads as a plain tab
stop — and a tab stop is a *starting* position, not a cap: a left text that overruns it takes
the width it needs (up to whatever the right column leaves) and pushes the bridge along, rather
than wrapping inside its column with most of the row sitting empty beside it. Rows that do fit
still start their bridge at the same x, which is the whole point of the setting. Under a `Fixed`
bridge the split is a real division of reserved space, so it stays a cap there. Under `Natural`,
two texts that together overflow the row shrink in proportion rather than letting whichever comes
first swallow the row and wrap the other out of existence.

Column widths are measured through the same `QTextLayout` the paint pass lays the run out with,
and rounded up to a whole pixel. A column sized from a natural width is handed that width straight
back as its line width, and a measurement landing a fraction of a pixel under what the layout then
asks for is enough to break the line — text wrapping inside a column measured to fit it.

From there **one placement path covers every combination**: whatever the columns leave over
becomes the bridge, and the row is aligned within the section by `bridgeRowAlign`. That
alignment only moves anything for `Natural` + `Fixed`, because every other combination has
already consumed the full width — an invariant worth keeping, since it is what the editor's
field visibility is built on, and it is asserted across the whole mode matrix.

`bridgeSpanEmpty` lets a side with no text give its column up to the bridge, for a heading
row inside an otherwise bridged list. It is confined to a filling bridge: a fixed one has
nothing to cover the freed space with, so collapsing the column there would only shorten the
row — and would break the invariant above. Under `Natural` an empty side already measures
zero, so the flag only really bites under `Split`, where the column is reserved whether or
not anything is in it.

**`rowSubtitles`** stacks a second line under each side of every row, from the entry's own
`subtitle` and `secondarySubtitle`, in a style each: the two sides of a bridged row are already
styled apart, and a subtitle that could not follow the line above it would be the one part of the
row unable to. Both sides go through `layoutTitleSubtitle` whether or not they carry one, so a row
without subtitles is measured and drawn by the very code that always drew it — an empty line
takes no height and no gap, so the pair collapses to the single line a bridged row has always been.
A column is sized from the wider of its two lines, and the leader hangs off whichever line ends up
**on top**, the rule a bridged logo row already follows, so adding a subtitle under a name leaves
the leader exactly where it was.

Finally, the three parts share a **baseline** rather than a top edge, anchored on whichever
reaches lowest so nothing climbs into the row above. That is what keeps a leader running
through the middle of the text when the two sides are set at different sizes; when they
match, every offset is zero and the result is what it always was.

The baseline is taken from the **laid-out line**, not from `QFontMetricsF::ascent()`. The two
part company as soon as anything other than the family's own engine supplies a glyph — one
character falling back to another font is enough, and the gap runs from one pixel to eight
depending on the families involved — and a row measured against one ascent while its glyphs are
drawn against another sits its two sides visibly apart for no reason the document can explain.
Measuring it the way the paint pass positions it is the same rule the rest of the layout follows.

### Bridge artwork

A bridge drawn from a string can only ever be whatever characters the font happens to carry, at
whatever weight it draws them: `" . . . . . . "` is a leader by coincidence, and its dots change
size, shape and spacing with the typeface. So a bridge is **drawn from an SVG tile** instead,
and the string is one type among several rather than the only option.

`model/BridgeArt.{hpp,cpp}` is a **table**, not a switch. Each row is an id, a display name, the
markup for one tile, the tile's aspect and what it does when stretched — and that is the whole
of what a bridge type is. Adding one (a chain, a zigzag, a rule with a diamond in the middle) is
a row and a locale string; nothing in the renderer, the editor or the persistence format knows
which types exist. `Custom` is the same mechanism pointed at a file the user picks.

Three decisions hold the rest of it together:

**A tile is described in units of its own height.** The markup is drawn in a box one unit tall
and `aspect` units wide, and `bridgeTypeSvg` derives the `viewBox` from `aspect` so the two
cannot drift. One number — `bridgeThickness`, in pixels — then sizes the whole thing, and
because it is vector art it is as crisp at 3 px as at 30 without a font to supply it.

**Art is a stencil, not a picture.** The built-in tiles are painted white so the renderer can
rasterize them and fill the silhouette with a `TextStyle`, by default the section's own: the same
color, the same gradient mapped over the same block, the same outline, the same shadow the words
either side get. That parity is the default because a leader belongs to the row rather than
sitting on it — and it is exactly what gets in the way when the leader is the part meant to stand
out, which is what `bridgeStyle` is for; see *The bridge's own ink* below. The one thing there is
no path left to stroke, so an outline grows the silhouette by a ring of offset copies instead,
dense enough that consecutive ones overlap within half a pixel. Only a custom file has colors of
its own worth keeping, so only there does `bridgeTint` get a say.

**Tiling belongs to the type.** `Spread` types (dots, dashes, diamonds) keep whole tiles at
their own size and open up the space between them, so a leader's dots stay round however long
the run is. `Scale` types (line, double line) are continuous and have nothing to count, so both
filling modes stretch one tile across the gap exactly — tiling a rule would leave it short of
the gap by up to a whole tile, which on an unbroken line reads as damage rather than design.

`bridgeOffset` lifts the art off the baseline it otherwise rests on, which is the difference
between a run of leader dots and a rule through the middle of the text, and `bridgeGap` keeps it
clear of the words at each end. Both are confined to art: a text bridge carries its own spacing
in the string the user typed, and applying either to it would move every bridged row in every
document written before this existed. `Text` is likewise the **load-time** fallback for
`bridgeType`, while `Section::makeDefault` hands out `Dots` — the same bargain `logoPlacement`
struck, and for the same reason.

### The bridge's own ink

A bridge drawn in the section's style is a leader that belongs to its row, which is right up to
the moment the leader is the thing being designed: yellow dots under white names, a rule carrying
a sweep the words do not. `useBridgeStyle` turns the section's `bridgeStyle` on for that, and
`Document::effectiveBridgeStyle` is the one place the two are reconciled — nothing paints a bridge
without going through it, the same guarantee `effectiveStyle` gives the text.

**It merges rather than replaces, and it merges only the ink.** The fill, the gradient, the
outline and the shadow come from the bridge style; the family, size, weight, alignment and line
spacing stay the row's. That split is not a simplification, it is what makes the feature free:
every width, baseline and height a bridged row is built from is measured off the fields the merge
leaves alone, so a leader that has been recolored reserves exactly the width it did before and
nothing else in the row moves for it. A text bridge is still set in the face the words either side
of it are, at their size — the string is what the user typed, drawn in a different color.

It follows that a preset written for a run of headings can be pointed at a leader without dragging
a heading's font size across with it, which is why `bridgeStylePresetName` binds to the same
document presets everything else does rather than to a second, ink-only library. The designer's
editor for it hides the rows it does not use (`StyleEditor::setInkOnly`) and carries their values
straight through rather than reading them back off the hidden widgets, so editing a bound preset
from there cannot quietly rewrite the font of every section following it.

The override is resolved per section rather than hoisted beside `effectiveStyle`, because it
returns by value — a merge has nothing to return a reference to — and only the two bridged shapes
have any use for it. `effectBleed` is the exception and asks every section for it: a separately
inked bridge can carry a heavier shadow than either text beside it, and letting the bleed's
predicate disagree with the layout switch about which types draw bridges would clip that shadow at
the edge of the section's picture for exactly the sections it was wrong about.

The one place it does not reach is a custom tile with `bridgeTint` off, which is painted to the
strip in the colors it was authored with before any of this runs. The designer hides the whole
group in that case rather than offering settings that do nothing.

Tiles are parsed into a `BridgeArtCache` that lives for the length of one measure or render
rather than being kept between them, unlike `LogoCache`. A tile is a few hundred bytes of
markup, so the cache exists to avoid re-parsing once per *row*, not once per render — and
rebuilding it each time is what makes a custom SVG edited on disk show up in the next rebuild
with nothing having to watch the file.

### Section dividers

A divider is **lanes of lines and pieces**. The model is `Divider` in `model/CreditsModel.hpp`,
implemented in `model/Divider.cpp`:

- A `DividerElement` is either a **line**, which stretches, or a **piece**, which is drawn once at
  its own size: a shape from the library, a word set in the section's style, or an image. A line
  takes a share of whatever room its lane has left over — its `weight` against the other lines' —
  and fills it with a rule, a taper, a run of dots, or nothing (a line of `None` is plain space).
- A `DividerLane` is a row of elements with a thickness, an inset at each end and a vertical nudge
  of its own. Lanes stack top to bottom about one midline.
- A `Divider` holds the lanes, whether it is `symmetric`, the gaps, and its own length and
  alignment inside the content column.

There are no slots. An end, an arm and a middle are places in the row: an arrow capping a rule is
`Arrow, Line`; a label leading one is `Text, Line`; diamonds at the thirds are
`Line, Diamond, Line, Diamond, Line`. Where a piece sits along the rule is the weights of the lines
either side of it rather than a setting of its own, which is what replaced the old center-position
field. This one shape covers everything the fixed slots did and a good deal they could not:
several ornaments along a line, a different end at each side, a word at one end only.

**Symmetric is the default and the ordinary case.** Each lane's list is then its left half, outside
in, and `Divider::drawnRow` returns the list followed by its reflection: the same elements in
reverse, each with `flip` toggled. A piece written last can sit on the center line instead —
`DividerLane::centerPiece`, on by default — and is then drawn once rather than either side of the
axis, which is what a diamond in the middle of a rule wants; off, a pair meets in the middle.
Switching symmetry off shows the list as the whole row, unchanged, so nothing is lost either way.
A flip mirrors artwork; a word and an image are never set backwards, so for them a flip reflects
the lean instead, which keeps a tilted year at one end the answering figure to the one at the
other.

**Each lane is laid out on its own** (`layoutDivider` in `RollRenderer.cpp`): pieces are measured
at the lane's thickness, the joins between neighbours are worked out, and the lines share out what
is left by weight. The shares are water-filled against each line's `minLength`; when the lane is
too narrow for those minimums, the pieces marked `optional` are dropped first, all together, so a
lane loses its flourishes before its rule is crushed. A lane with no weighted line to take up the
slack is centered, and one too wide for itself overflows evenly either way. Lanes stack by their
own thicknesses plus `laneGap`, and the divider's height is whatever everything in it actually
covers, offsets and turned pieces included, so a section is always exactly as tall as what it
draws.

**Joins.** Two pieces are held `pieceGap` apart; a line keeps `lineGap` clear of a piece beside it.
Both reach below zero, where they push the parts into each other instead, bounded at half the
narrower piece so nothing passes through anything. A line with `join` set runs under its
neighbours as far as their middles, so a diamond sits *on* the line and an arrowhead closes it
with no blunt end showing. Every tinted part of a divider is inked as one silhouette, so an overlap
shows no seam.

**One ornament can break every lane.** A piece with `spanLanes` set cuts the other lanes' lines
around itself, held clear by the line gap. The lines are laid out first as spans, the cuts are
subtracted, and only then are the spans tiled, so a cut never leaves half a dot behind. Three
different rules broken by one diamond is the figure this exists for.

**Colors.** A piece or a line with `ownColor` set is inked in that color, keeping the divider's
outline and shadow so it still belongs to the figure. `paintDividerArt` groups the tinted artwork
by ink — the divider's own first, then one silhouette per distinct color — so a gradient or an
outline still runs across everything that shares an ink rather than restarting at every part.

Every shape declares its height as a multiple of the line it belongs to (`height` in the shape
table), so a lane's thickness sizes everything on it and an arrowhead stays an arrowhead when a
lane is made heavier. A line is the exception: it is drawn at exactly the lane's thickness, times
its own `scale`.

**Loading an older document.** A divider written before lanes has no `divider` object, and
`Divider::fromLegacy` builds the one its fixed slots describe, once, in the loader, so nothing past
it ever sees the old shape. It is symmetric whenever the old divider was — mirrored ends, a centered
middle, and a middle that reads the same both ways — with the end, the rule and the first half of
the middle as the left half, and an odd middle's own center piece on the axis. Otherwise it is the
whole row: the left end, a line weighted by the old middle position, the middle, a second line, and
the old right end reversed and flipped as it was always drawn. Several old rules become that many
lanes: the middle one carries the ends and ornaments, set to span lanes; the rest carry the rule
alone, inset by their distance from the middle. An even count has no middle lane, so the ornaments
ride on the one above the midline and are nudged down onto it. Every fallback matches the old
loader's, so a section that never carried a key becomes the divider it was always drawn as.

**Finished designs are a starting point, not a binding.** `model/DividerDesigns.{hpp,cpp}` holds
twenty complete dividers — an arrow rule, a needle, three lines, a railway, a two-tone, a heading
rule and more — each a `Divider` figure written the way the editor shows it. Applying one replaces
the figure and keeps what is about the section rather than the figure: the divider's length,
alignment and tint, and the section's style, padding and panels. Nothing is remembered, so retuning
a design in a later release cannot move a divider somebody has already worked on.
`sameDividerFigure` answers the other way round, which is how the editor's picker says truthfully
whether a divider is still one of them; it skips what the figure does not consult (the lane gap
with one lane, a built-in shape's leftover file), so a divider is not called changed over a number
it cannot show. `Section::makeDefault` takes its divider from this table, so a new one is a design
too.

**A divider can draw itself on.** `Divider::reveal` sweeps it in from the center, the left or the
right as it scrolls into frame. It is driven by the divider's *position on the canvas* rather than
by a clock, so it looks the same at any scroll speed, paused, or scrubbed to by hand: it begins
when the divider's middle rises past `revealStart` of the way down the canvas and is complete once
it has risen a further `revealLength` of the canvas height. Both are shares of the frame rather than
seconds, which also keeps them correct after a speed change — scroll speed is not part of the
layout, so a time-based reveal would go stale without a rebuild.

None of it touches the picture. The layout gives a top-level divider's layer a `LayerReveal` — its
own box, found by running the section's layout once more through a box collector, its bleed, and
its anchor — and `composeFrame` cuts that layer's draws horizontally to the span drawn so far,
cutting the source rectangle by the same share. Every consumer already executes draw items as
target and source rectangles, so the GPU source, the designer's playback and a scrub all show the
same reveal from one implementation. An animated image inside a revealing divider is cut with it.
A view that is not the canvas — the designer's roll laid end to end — leaves `canvasHeight` at zero
and shows every divider whole. The reveal is left out of the layer key, because changing it changes
how much of the picture is shown, never the picture. A divider inside a sticky block is part of
the block's picture and arrives with the block.

**Saved dividers live in the machine-wide library** alongside styles and backgrounds, as a
`divider_presets` array in the same file. A saved divider is a copy rather than a binding — picking
one writes its figure into the section exactly as a built-in design does — so unlike a style it
needs no rename trail: no document holds its name. The design picker lists the built-in designs and
then the saved ones under a heading of their own, rebuilt whenever the library's serial moves, and
names a divider after the saved design it matches when no built-in one does.

### Title and subtitle rows### Title and subtitle rows

A `TitleSubtitleList` entry is two texts stacked rather than two texts on a line: `text` above
`secondaryText`, drawn in the section's primary and secondary styles respectively. It is the
same pair of fields a `Bridged` row carries, and deliberately so — the two types are the two
ways the same content wants to be set, so switching between them keeps every entry intact,
which is the whole reason `Section` is one struct. `MultiTitleSubtitleList` is that entry
placed into columns, sharing the multi-list's `columns`, `columnGap` and `fillAcross` and
folded into the same layout branch; a row is as tall as the tallest pair in it, so a title
that wraps pushes the next row down rather than overlapping the pair beneath it.

`TitleWithSubtitle` and `HeaderWithSubtitle` are that same stack as a **single heading**: the
pair comes off the section's own `text` and `secondaryText` rather than off an entry, and goes
through the very same `layoutTitleSubtitle`. That is why the helper takes the two strings rather
than the thing holding them — a heading and a list entry keep them in different places, and
everything that *shapes* the stack (`subtitleGap`, `subtitleFirst`, both styles) lives on the
section either way. The alternative, a one-entry list, was rejected on both ends: it would put
an entry table in the editor for a section that can only ever hold one pair, and would leave a
second entry to be silently drawn by a type with nowhere to put it.

`secondaryText` is kept whatever the type, like every other field on the struct, so a heading
switched to something else and back keeps its subtitle. A type that does not stack one never
reads it — the layout branch passes an empty string in its place rather than testing the field —
which is what makes a `TitleWithLogo` with a stray subtitle on it measure and draw identically
to one without.

Three things decide how a pair reads:

**`subtitleGap` is a separate number from `entryGap`,** because the two say opposite things:
one binds the two lines of an entry together, the other holds consecutive entries apart. A list
where they are equal is not a list of pairs at all — it is a single run of alternating lines,
with nothing but the styles saying which line belongs to which. That is also why
`makeDefault` hands out a wider `entryGap` than the other list types get, and turns
`useSecondaryStyle` on with a smaller size behind it: a pair drawn in one style at one spacing
is a `TextList` with twice as many rows.

**`subtitleFirst` moves the placement and nothing else.** `text` is still the title in
`style` and `secondaryText` still the subtitle in `secondaryStyle` when it is set, so flipping
the order never migrates content between the two fields and never relabels the columns of the
editor's table. Name-over-role and role-over-name are the same document with one flag between
them.

**Each line is aligned by its own style,** within the full section (or column) width, rather
than the two being measured and placed as one group the way a `Hug` logo row is. A pair is
already the full width of what it is given — unlike that logo row, which is narrower than its
box by construction — so there is no group left to place, and aligning them separately is what
lets a title sit hard left with its subtitle under the right-hand end of it. `sectionAlign`
still moves the whole list, since it moves the box both lines are laid out in. A `Hug` logo row
is the one case where a pair is *not* given the full width: there the group is sized from the
wider of the two lines and both are laid out into that one column, so the two still align
against each other rather than against whatever the section left over.

An empty line takes neither height nor gap with it, so an entry carrying only one of its two
texts occupies exactly what that one line does. That is what lets a heading row sit in an
otherwise paired list without reserving a blank line's worth of space for the text that is
not there — the same courtesy `bridgeSpanEmpty` extends to a bridged row, arrived at without
needing a setting because a stack has nothing to redistribute.

### Text fills, outlines and shadows

A `TextStyle` says what the glyphs are *filled* with as well as what font they are set in.
`TextFill` picks between the plain `color` and a linear or radial `GradientSpec`; on top of
that a style may carry a `TextOutline` and a `TextShadow`.

Three decisions are worth recording:

**A gradient is mapped over the block of text being drawn** — one title, one list entry, one
side of a bridged row — not over the canvas and not over the strip. Mapping over the strip
would make a stop's color depend on how long the roll happened to be, so adding a section at
the bottom would restyle everything above it. Per block, a run of names all share the same
sweep as each other. The block is the run's *laid-out* height and the horizontal extent its
lines actually ink: laid-out height rather than ink bounds is what keeps a bridged row
coherent, since a run of leader dots inks only a few pixels of height and mapping the sweep
onto that would cram the whole gradient into the dots while the text beside them showed a
sliver of it. `textFillBrush()` is exported from the renderer so the designer's gradient
swatch is painted by the same mapping rather than a second copy of it that can drift.

**Nothing here takes part in layout.** An outline or a shadow paints outside the text's box
without growing it, the way a CSS `text-shadow` does — otherwise switching a preset's shadow
on would reflow every section bound to it and change the roll's duration. The cost is that a
section can paint outside its own box, which the tile loop has to know about: `effectBleed()`
reports the furthest any style reaches and `render()` widens the range of sections it visits
per tile by that much, so a shadow cast across a tile boundary is drawn into both tiles
instead of being cut off at the seam. A section that only places logos counts for that too —
see below — so the bleed is taken over every visible section that sets text *or* draws artwork.

**A logo casts the style's shadow as well.** A section's `TextStyle` is what says a shadow is
wanted, and a wordmark used as a heading is that section's content as much as a line of type
would be; leaving it flat while the headings either side of it were lifted off the background
made the setting look broken rather than deliberate. The artwork is its own silhouette — its
alpha is the shape — so there is no path to offset, only the image recolored to the shadow's
ink at the size it is about to be drawn, softened by the same box passes as everything else.
The outline is deliberately not carried across: a stroke around a photograph's rectangle is a
frame, which is a different feature wanting its own controls, not this one applied to art.

**Effects render through glyph paths, plain text does not.** `QTextLayout::draw()` can only
put a pen color through the glyphs, so a style with a fill, an outline or a shadow is
converted to a `QPainterPath` by way of `QRawFont::pathForGlyph` — which keeps the shaping
`QTextLayout` already did, unlike rebuilding the run from the source string. A style with
none of the three keeps the original `layout.draw()` path, so documents that predate this
rasterize exactly as they did before. Outlines are stroked at twice their width underneath
the fill, which covers the inner half back up and leaves the outline growing outward only.
Shadows are drawn into a scratch buffer and softened with three box passes; the buffer is
bounded, and a blur too large to buffer falls back to a hard shadow with a log line.

An underline or a strike-out is not a glyph, so the effects path draws no rule at all unless one
is put there: the decorations are built as rectangles from the laid-out lines and **united** with
the glyph path, so the outline is stroked around letters and rule together and the gradient runs
across both. United rather than added, because two overlapping contours wound opposite ways
cancel — adding the rule would punch its own shape out of every descender it crossed. The plain
path leaves the rules to `QTextLayout::draw()`, which does them from the font's own flags.

All of that cost lands on rasterization, which happens once per document change on the render
thread, not per frame — playback still draws the same tiles it always did.

### Backgrounds

A **panel** is a rectangle drawn behind something: a color, a linear or radial gradient, or an
image; four corner radii; an optional border; a per-side outset and an opacity. `BackgroundPanel`
carries all of it, and the whole of the design turns on one rule.

**A panel never takes part in layout.** It is painted behind a box the layout has already decided
and its outset reaches outside that box exactly the way a text shadow does — see *Text fills,
outlines and shadows*, which this is deliberately modeled on. Switching a panel on, at any size, on
any slot, cannot move a section, grow the roll or change how long it runs, so a roll can be given
cards and bands after it has been timed. The cost is the same cost a shadow pays: `sectionBleed`
counts the outset, so the section's picture is grown to hold the band rather than cutting it off at
the section's own edge. A `Spacer` with a panel is why that bleed is taken over *every* type rather than only the
ones that set text or place artwork — a spacer draws nothing else at all, and a band across one is a
design rather than an oversight.

The room **inside** a panel is the padding a section already has. `paddingTop`, `paddingBottom` and
`marginX` say how much air its content gets, they already take part in layout, and a panel drawn
around the outside of them is the panel anyone would draw by hand. The outset is for the other case
— a band that has to reach *past* the section's box, out to the edges of the frame — and is per side
because reaching past one edge is a different want from reaching past all four. Its one bound is the
roll's own extent: the strip is exactly as tall as the layout made it, so an outset on the first or
last section has nothing outside the roll to be drawn into.

**Eight slots, not eight fields.** A section can carry a panel behind itself and behind each of the
things it draws:

| Slot | Behind |
|---|---|
| `Section` | everything the section draws, over its whole height including its padding |
| `Title` | the primary text block: a heading, or the left-hand column of a bridged row |
| `Subtitle` | the secondary text: the line under a heading, or a row's right-hand column |
| `Logo` | each logo the section places, hugging the artwork |
| `Entry` | each row of a list, or each cell of a grid, across the width the list occupies |
| `EntryAlt` | every *other* entry instead, for a striped list; see below |
| `Bridge` | the leader joining the two sides of a row |
| `Divider` | a Section Divider's artwork, over the box that artwork occupies |

A slot rather than a named field apiece, because eight `BackgroundPanel` members would be eight
copies of the same save/load, eight branches in the editor and eight places for a new panel setting
to be forgotten. Persistence, the editor and the renderer each say it once and ask which slot they
are dealing with. `backgroundSlotsFor` says which of them a type has anything to sit behind, derived
from the existing predicates rather than tabulated beside them for the same reason
`sectionUsesSecondaryText` is: "does it place logos" already answers "can it have a panel behind a
logo", and a second table is a second place for the answer to drift.

Two of the mappings are worth naming because they are not the obvious one. In a **bridged row** the
two text slots are the row's two *columns* — which is exactly how the two styles map, `style` being
the left side and `secondaryStyle` the right — so each side's panel goes behind that side's whole
block, subtitle and all. And a **plain list** is offered no title slot at all: its line and its entry
are one rectangle, and two names for the same place would be two settings drawing over each other
with no rule for which won. A pair-shaped list has both, and they mean different things: the entry
panel is the pair, the two text panels are its lines.

A section holds **the slots it has been given** rather than all eight always — `QVector<SectionBackground>`,
one entry per slot. Three things fall out of that. A section with no panels costs nothing to copy
onto the undo stack and writes nothing into the scene collection, which is every section in every
roll written before this existed. A slot can be told apart from a slot deliberately set to draw
nothing, which is the whole of how **striping** works: a list with no alternate draws `Entry` behind
every row, and a list that *has* an alternate draws it behind the odd-numbered ones — so an
alternate left on `None` is how every other row is left bare. And the order is preserved, so the
designer lists them the way they were added.

**Measuring twice, but only when it pays.** A panel goes under something whose rectangle is only
known once that thing has been measured, and measuring text twice is the most expensive thing this
renderer could casually start doing. So `SectionPanels::wants` is asked first: a slot with nothing in
it — every slot on every section until somebody sets one — costs one comparison and the content is
laid out exactly once, as it always was. Only a slot that will really paint pays for the extra
measure. The section's own panel is the same trick one level up: it needs the section's finished
height, so a paneled section lays itself out once with no painter and then draws, with the
recursion terminating on the painter being null.

The gradient mapping is shared outright rather than copied. `gradientBrush` in
`render/BackgroundPainter.hpp` sweeps a `GradientSpec` over a rectangle, and `textFillBrush` is a
thin wrapper over it — which is what keeps a panel's sweep and the heading in front of it at the
same angle rather than two implementations that agree today. `GradientSpec` itself moved to
`model/Gradient.hpp` for it: a section carries its panels before it carries its styles, so leaving
the type in `CreditsModel.hpp` would have meant a circular include or a second copy of four fields.

A **border** is stroked along a path inset by half its width, so its outer edge lands exactly on the
panel's bounds. Stroking the bounds themselves would put half the width outside them, which would
make a heavier border a wider panel — and the bleed, which counts the outset alone, would stop
describing what is painted. An **image** is clipped to the panel's own path rather than to the
rectangle around it, which is the whole of what makes a rounded corner mean anything to an image
fill: `Cover` crops to the shape, not merely to the box the shape sits in. An animated file
contributes its first frame only; the strip is rasterized once and scrolled, and a panel — unlike a
logo — has no quad of its own to be drawn from.

### Background presets

A slot binds to a named `BackgroundPreset` on the document exactly the way a section binds to a
`StylePreset`: the named panel is what is drawn, the slot's own copy is kept untouched underneath,
and a name that no longer resolves falls back to it rather than failing. Everything that paints a
panel goes through `Document::effectiveBackground` rather than reading `Section::backgrounds`
directly, so a binding cannot be bypassed by forgetting to resolve it at one paint site.

They are a **second collection** beside the text styles rather than a field on `StylePreset`, on the
document and in the machine-wide library alike. A panel and a typeface are not one decision made
twice: the card behind a sponsor logo has no font to set, and a heading style is wanted behind
several different panels as often as not. Keeping them apart also keeps the namespaces apart, so a
background called `Card` and a text style called `Card` are two things and neither shadows the other
— which is also why the library keeps **two rename trails**, one per collection.

The mechanics of a trail — collapse the chains, drop the entry when a name is created again, never
follow a cycle — are written once as free functions over a trail and used by both, because they are
exactly the same three rules whether the name belonged to a typeface or to a panel.

`Document::refreshLinkedPresets` brings both collections up to date in one call rather than leaving
the panels to a second one a caller has to remember. Everything that wants one wants the other — the
designer's file watcher and the source's poll both mean "the library moved" — and a roll that
followed its styles but not its panels would be the kind of half-update nobody would think to look
for.

### Style presets

A `StylePreset` is a named `TextStyle` on the document. A section may bind to one by name
(`stylePresetName`, and `secondaryStylePresetName` for whichever second text the type carries
— the right-hand side of a `Bridged` row, or the subtitle of a title/subtitle list);
everything that lays text out goes through `Document::effectiveStyle` /
`effectiveSecondaryStyle` rather than reading `Section::style` directly, so a binding cannot
be bypassed by forgetting to resolve it in one branch of the layout switch.

Binding is **non-destructive in both directions**, the same way changing a section's type
is. A bound section keeps its own `TextStyle` untouched, and a name that no longer resolves
— a preset deleted, or a document moved between machines — falls back to it rather than
failing. Deleting a preset also clears the bindings that named it, so a later preset reusing
the name cannot silently recapture sections the user had let go.

In the designer, a bound style stays editable and an edit to it *is* an edit to the preset.
That is the whole point of the feature: "restyle every header" is one change, not one change
per header.

### The style library

A preset on a document restyles one roll. The **style library** is the same idea one level up:
a single JSON file under the plugin's config directory (`obs_module_config_path`,
`style-presets.json`), shared by every source, every scene collection and every profile on the
machine.

It holds two collections — the text styles and the panels drawn behind them — under separate keys,
with a rename trail each. A second collection in the same file rather than a second file, because a
house style is one thing to publish, back up and carry between machines whether it is a typeface or
the card behind it. Everything below is written about the styles and is true of the panels word for
word; the manager window carries a picker saying which of the two its lists are showing, since
publish, link, copy, rename and delete mean exactly the same thing for either kind.

A document does not copy out of it and forget where the style came from. A section binds to a
preset by name exactly as it always has; what changes is that the document's own `StylePreset`
entry may be marked **`linked`**, and `Document::refreshLinkedPresets()` pulls the library's
current values into every linked entry whenever the library moves. Two things fall out of doing
it that way rather than resolving through the library at paint time:

- **The renderer never learns the library exists.** It reads the document's presets, off the
  render thread, with nothing to lock — the same code as before this feature.
- **The copy left in the document is the fallback.** A scene collection opened on a machine
  with no library file renders exactly as it was last saved, rather than dropping every bound
  section back to its own untouched style. A linked preset the library has *lost* keeps its
  copy for the same reason.

Two paths keep it up to date. The designer watches the file (`QFileSystemWatcher`) and reloads
when it changes, so a preset edited in another OBS window restyles the preview as it is typed.
The source polls, and queues a rebuild only when a style bound to *that* document actually moved.

The poll is split in two, because looking at the file is a `stat` and a `stat` is a blocking call
on whatever thread makes it. `video_tick` runs on the thread compositing the whole program, so what
happens there is an addition and an atomic read: once a second it asks the render thread to call
`StyleLibrary::pollForChanges` — rate-limited inside, so several sources asking at once costs one
stat between them — and every tick it compares `StyleLibrary::serial()` against the number this
roll last saw. Rare enough to be invisible on a warm cache, a `stat` on that thread is exactly the
kind of stall that reads as the roll catching on a cold one or behind a filter driver.

The serial is per source rather than the poll's own answer for a reason beyond where the stat runs:
the poll has one answer to give, so whichever source's turn came up would consume the change and
every other roll on the machine would go on rendering the style the library no longer holds.

Editing a bound style in the designer is where the two levels meet. For a local preset it is
what it always was — an edit to the preset. For a linked one it would be an edit to every roll
on the machine, so the designer asks which is meant: change it everywhere, or fork a copy that
belongs to this document alone. Forking is the default, because it is the answer that cannot
surprise anybody else, and the question is asked once per preset per window rather than once
per keystroke. "Don't ask again" is only offered for *change everywhere*: a remembered fork
would quietly make the library read-only from the editor with nothing on screen to turn back on.

Nothing is migrated. A document that already had presets keeps them, unlinked, and the
`StyleLibraryDialog` — two lists with the traffic between them in the middle — is where one is
published into the library, linked out of it, or copied out of it without the link.

**Renaming.** A binding is a name, so renaming a preset in the library would, on its own, leave
every roll on the machine pointing at a name that is no longer there. They would keep rendering —
each carries its own copy — but they would have quietly stopped following the library, which is
the one thing linking them was for.

So the library keeps a **rename trail**: `old name → current name`, in the same file. Anything
brought up to date against the library follows it (`Document::applyLibraryRenames`), renaming its
own linked preset and rewriting every section binding that named it — `stylePresetName`,
`secondaryStylePresetName` and `bridgeStylePresetName` alike. The open designer migrates as the
rename is made, other loaded sources on their next poll, and a scene collection that was not open
at the time whenever it is next loaded. Nothing reaches into another collection's file behind
OBS's back to do it, which is what makes "a collection nobody has opened in a year" a case that
works rather than a case that is documented.

Three details keep the trail honest. Chains are **collapsed** as they are recorded, so `A→B` then
`B→C` leaves both `A→C` and `B→C` and no document has to walk a path. A name that is **created
again** drops its own trail entry, or a preset renamed away and then re-made under the original
name would send the rolls bound to it off to the renamed one. And a rename is **not followed into
a clash**: a document that already has a preset called `Titles` keeps its link under `House`,
because merging two presets would restyle sections the user never chose the survivor for.

A migration is a change to the document, so it is written back: `Document::load` reports through
its `migrated` flag that the settings it just read are now the old shape of the roll, and the
source rewrites them on the next tick — outside `update()`, since writing settings from inside
`update()` is how a source calls itself in a circle.

### Persistence

`Document::save`/`load` write directly to the source's settings object. Section lists are
`obs_data` arrays of objects; ending-action fields are flat `ea_`-prefixed keys on the same
object so `obs_properties` can bind to them without the source marshaling a sub-object on
every edit.

Enums persist by **string id**, never by ordinal (`sectionTypeId`, `endingActionId`,
`hAlignId`, `backgroundSlotId`, `backgroundFillId`, …). The enums can be reordered freely; only the
id strings are contractual.

A section's background slots are written only when it has any, and its children only when it holds
any. Both are for the same reason: a section that has never been given a panel is every section in
every roll written before panels existed, and an empty array apiece would grow all of those scene
collections for nothing.

Font sizes are stored and laid out in **pixels**, not points, so a roll renders identically
regardless of the DPI of whatever screen OBS happens to be running on.

**The format is versioned.** `schema_version` is written on every save; a document without one is
version 1. Nothing branches on the number -- every reader recognizes the shape it is given, which is
what lets a version 1 document load exactly as it always did -- but an older document is reported
back as migrated so its settings are written once in the current shape, and a newer one is logged.

**Bundled fonts are named by their hash.** Version 2 writes each one zlib-compressed with its SHA-256
beside it, and loading goes through a process-wide store of decoded fonts keyed by that hash. This is
not about disk: `update()` reloads the whole document on OBS's compositing thread once per frame of a
slider drag, and base64-decoding a couple of fonts there was most of a hundred milliseconds a frame.
A font already decoded is handed back as the same bytes, two rolls carrying the same font share one
copy, and a font the store alone still holds is let go when the next one arrives.

**A change is noticed by comparison, not serialization.** Whether an update changed what the roll is
made of is `Document::contentOnly()` compared with `operator==` -- defaulted across the model, so a
field added later is compared without anyone having to list it. It replaced a key built by saving the
whole document to JSON twice per update, which on a long roll cost more than everything else in the
update put together.

A style's face travels as the face's own name (`style_name`) with `bold` and `italic` written
beside it rather than instead of it — they are what renders on a machine without that exact face,
and they are the whole of what a reader older than the picker sees.

### Containers

`sectionHoldsSections` is true for `StickyBlock`, `Group` and `Row`, and `children` nests: a
container holds containers, to `kMaxSectionDepth`, which is where the loader stops reading rather
than recursing for as long as a hand-written file tells it to.

Nothing about a child is special. `layoutSection` takes a `Frame` -- the part of the canvas it lays
out in -- which is the whole canvas for a section in the roll, the container's content box for a
group's child, and one cell for a row's. A row measures each cell first (the same call, no painter),
takes the tallest as its height, and lays each out again at the offset `cellAlign` gives it; a cell's
share of the width is its section's own `sectionWidth` against its neighbors', so the one number
means "how wide" in both places. Markers in a row take no cell.

A group or a row is one top-level section: one layer, one span for the pager, one cache key (the
hash covers `children`). That is what keeps a group together on a page, and what makes the
pager never split one. The layout tree still knows every section inside it: each `LayoutBox`
carries the `path` of the section it belongs to, so the designer's preview selects and outlines a
child of a container, not just the container.

### Variables, markup and conditions

`Document::resolved()` is the document as it is drawn, and the renderer never lays out anything
else (`documentForDrawing`): `{name}` replaced from `variables` (saved, the roll's own) and then
`ambientVariables` (never saved; `refreshAmbientVariables` asks the clock and the frontend),
lists deduplicated and sorted, and a
section whose `condition` fails marked invisible. Indices are unchanged, so everything that names
a section by index still does. The document that is edited and saved is never touched, which is why
a sort can be switched off again.

Every text of the resolved document is **markup**, whichever way the roll is set: with
`Document::markup` on, what was typed with its variables filled in (`expandVariables`, which
escapes a value so that it reads as itself whatever it holds); with it off -- the default for a
roll saved before schema 3 -- the text escaped whole (`escapeMarkup`). So the renderer has one
thing to read and no flag to ask about.

`parseMarkup` turns markup into a `RichText`: the words, and `TextRun`s over them -- bold, italic,
or an inline icon over the one placeholder character holding its place. That is all the renderer is
given (`prepareText`): a styled run becomes a `QTextLayout` format range, and an icon's placeholder
is set transparent and letter-spaced to the icon's width, which `paintStyledLayout` then draws the
icon over through `paintInkedArt` -- so wrapping, alignment and measuring need no notion of an
inline object. Nothing is signaled in-band: an earlier cut marked runs with private-use characters
in the string, which ate the same code points out of text set in an icon font.

The source re-asks for ambient values once a second (`refreshAmbient`) and lays the roll out again
only when the *resolved* content changed, so a `{time}` nobody typed costs nothing. A change to
variables alone, from there or from `SetVariable`, never re-arms a running roll.

### Built-in icons

`src/icons/*.svg` is compiled in through `icons.qrc`. A logo path of `icon:<name>` is rendered by
`LogoCache` at the height asked for as a white silhouette, and `paintLogo` draws a silhouette
through the text style's ink rather than as a picture -- the same route a tinted bridge takes.

## Render pipeline

```
Document ──RollRenderer::layout()──> RollLayout ──timelineInputs()──> RollTimeline   (pure)
             (render thread; about       │  layers, blocks, logos,
              the cost of measuring)     │  boxes, content keys
                                         │
                RollRenderer::rasterize(layer, chunk, scale)    on demand, through a RasterCache
                (render thread, via ChunkPipeline)
                                         │
 each frame:  timeline.evaluate(t) ──> RollFrame ──composeFrame(layout, frame, view)──> DrawList
                                                                                       │
                                     CreditsSource: one shader, linear light ◀─────────┤
                                     PreviewWidget / harness: QPainter      ◀──────────┘
```

**Layers.** A layout is a list of pictures, each with a rule for where it goes: one per top-level
section, which scrolls with the roll, and one per sticky block, which goes wherever the timeline puts
the block. Composited in document order with premultiplied over they make the same pixels as painting
every section into one shared picture -- over is associative -- and the harness checks exactly that,
scene by scene. What separate pictures buy is that each can be rasterized, cached, uploaded and let go
of on its own: changing one name redraws one section, and a ten-minute roll holds only the part of
itself near the frame.

A section's picture runs past its box by what the section can paint outside it -- its shadows,
outlines and panel outsets, and on top of that room for type, which inks outside its own line by half
its size at ordinary leading and by more when the leading is tightened. The one shared picture this
replaced caught all of that in whatever lay underneath; a picture of its own has to leave the room
itself, and too little room is a clipped glyph. Pictures stop at the ends of the strip, which is as far
as the roll goes.

**Pieces.** A layer is not rasterized as one picture. `layout()` walks its tree and makes a
`RollPiece` for every leaf that paints -- a line of text, a logo, a panel, a leader -- and the piece is
the unit everything else works in: what is rasterized, cached, uploaded and evicted. (The code still
calls its index a chunk: `chunkKey`, `ChunkPipeline`.) A leaf taller than 1024 rows, such as a panel
behind a whole list, is cut into bands of that height. `rasterize` paints the one leaf into the
piece's rows and nothing else.

**A piece is keyed by what it draws, not where it sits.** A text leaf's key is its text, style, width
and kind; a logo's is its file, size and ink; a panel's is its settings and size; a leader's is the
section's bridge settings and width. The key also takes the fraction of a pixel the leaf starts on
and what is clipped of it, since those change its pixels, and nothing else of its position. So
editing one name in a list of four hundred redraws that name -- every line below it moved, and kept
its picture -- and a line that reads the same as another shares its picture and its texture. A leaf
with no key of its own falls back to its section's key and its place in the tree, which is always
right and merely redraws with the section.

**A piece is cut down to its ink.** `rasterize` crops each piece to the box of its non-transparent
pixels, keeping one transparent pixel round it so bilinear sampling fades out at the edge rather than
repeating the last row of ink, and records where it sits in `QImage::offset()`. Every consumer fits
its draws to that (`fitToPicture`).

**Groups.** Pieces lie over one another -- type over a panel -- so they are drawn in tree order, and
anything applied to more than one of them has to be applied to the result. Each `DrawItem` carries a
`group` (the roll, a card, a page) and `drawRuns` splits a draw list into runs of one group shown
alike. A run at full strength with no edge fade is drawn straight on. Any other is put together
first and then shown: `paintDrawList` uses a buffer over the rows the run covers; `video_render`
draws the run into a canvas-size float render target in linear light and shows that with the
shader's `Composite` technique, which applies opacity and the edge fade. Without this a card half
way through its fade would show its panel through its type.

Putting a run together is only needed where its pieces lie over one another. The source asks
`drawRuns` with where each piece's ink really lands -- its picture, cut down -- and a run in which
no two of those overlap is drawn straight on, each piece faded by the `Draw` technique as it goes:
the same pixels without a canvas-size pass. A roll of plain type with an edge fade is the usual
case. The QPainter consumers still put every such run together, which comes to the same thing.

**Atlas pages.** On the GPU a piece is not a texture of its own. `placeOnPage` packs pieces into
2048x1024 pages in shelves, a clear pixel apart, by copying each uploaded picture into the page
(`gs_copy_texture_region`), and `QuadBatch` sends the draws that follow one another from the same
texture as one draw call -- so a screen of names is one call rather than one a name. A place on a page
is never used twice; a page is released whole once nothing on it has been wanted for two seconds
(`sweep`), which suits a roll, since what was uploaded together stops being wanted together. Two
kinds of picture keep a texture to themselves: one taller than 256 rows, and one with ink on its
edge -- a band of a tall panel, which meets its neighbour exactly only because sampling past a
texture's edge repeats it, where on a page it would fade into the gap. The price is memory: a page
is 8 MB however full it is.

Qt blends antialiased type onto an
opaque surface with gamma correction but onto a transparent one without, so the edges of type over
an opaque panel are a shade thinner in the QPainter preview than when both were one picture; the GPU
blends the two in linear light.

**Laid out once, into a tree.** `layoutSection` measures and places a section and appends a
`LayoutNode` for it: a rectangle, the section it stands for, children, and at the leaves a `paint`
closure that draws one thing -- a line of text, a logo, a panel, a leader -- at the place layout gave
it. Nothing is laid out twice: an earlier cut ran the same function once with no painter to measure
and again with one to draw, for every chunk of every picture. Rasterizing is then nothing but calling one
leaf's closure (see Pieces above), so a four-hundred-name list never paints a row nobody asked for.
A panel that sits behind something whose size is
only known once it is laid out is added after it and moved before it in the child list (`slipUnder`),
rather than measured first.

Everything else a layout reports is read off the same tree by `flatten`: the boxes the designer's
overlay and hit-testing use (each with its section's path), animated logos, sticky blocks and the
cues of action markers. A row of side-by-side cells lays each cell out once and shifts its node to
the height the tallest one gave. Paint closures resolve logos and SVG art through the `Tools` they
are handed at paint time, not at layout time, which is what keeps file-dependency recording (below)
inside the rasterize that reads the file.

The renderer switches on a section's `kind`. A heading is one path -- the plain shapes are the
title/subtitle stack with an empty subtitle -- and every list is one grid of rows and cells in which
only the cell differs by `SectionListContent`; a list that does not use columns is the grid with one.

**Content keys.** Every layer carries a hash of everything its pixels depend on: the section as
written, every style and panel it draws with as resolved through the presets (so editing a preset
changes the key of exactly the sections bound to it), the canvas width, the fonts the roll carries and
the stand-ins it names, the picture's bounds, whether animated logos are holes, and a version for the
renderer itself. Two layers with the same key draw the same pixels, which is what lets a rebuilt roll
keep every picture it did not change -- on the render thread and on the GPU both.

Hashing is most of what a layout of a long roll costs, so a layout is handed the one it replaces and
a section it holds unchanged -- equal by `operator==`, at the same picture bounds, under the same
presets, fonts, width and animation choice -- keeps the key it had. Sections are matched in order with
a short look-ahead, so an insertion above does not cost every key below it.

Files on disk are tracked by **recording** them rather than by listing them. Every loader -- the logo
cache, the animation cache, the SVG cache -- reports the path it reads while a picture is being drawn,
and a cached picture is reused only while every one of those files has the size and modification time
it had. A field added later that names a file is covered without anyone adding it to a list.

**Alpha.** Premultiplied from end to end. QPainter draws into `Format_ARGB32_Premultiplied`, which is
`GS_BGRA` in memory on little-endian, and every picture is uploaded exactly as drawn and blended with
`ONE, INVSRCALPHA`. Two things rule out the straight alpha this used to unpremultiply into: a straight
picture has black under every transparent pixel, which bilinear filtering at a fractional scroll
position blends into the edge of the type as a dark fringe that shifts as the roll moves; and the
`SRCALPHA, INVSRCALPHA` straight alpha is drawn with applies to the alpha channel too, writing alpha
squared into any texture the source is first drawn into -- a filter, a nested scene, a transition.

**Color.** The source is sRGB-aware (`OBS_SOURCE_SRGB`) and composites in linear light, the way OBS's
own sources do, which is also what lets OBS put it on an HDR canvas correctly. Its one shader decodes
each premultiplied sRGB texel to linear, premultiplies again and applies the draw's opacity, scaling
all four channels -- scaling the alpha alone over premultiplied color would glow rather than fade.
The background color is linearized to match. Inside a picture QPainter still blends in gamma space,
which is what the designer shows; an antialiased edge composited over other content on the canvas
reads very slightly heavier, as it does for every sRGB-aware source.

**The compositor.** `composeFrame(layout, frame, view)` decides what is drawn from which picture,
where, in what order, at what opacity and cut to what -- sections, then their animated logos, then
each block that is showing with its own logos at its opacity -- and returns a draw list. The source
executes it on the GPU and the designer and the harness with QPainter; the decision is made once.
A view is either the canvas at a moment (blocks where the timeline puts them) or the roll end to end
(blocks back in their slots, which is the designer's pane).

**Asking for pictures.** Nothing rasterizes a whole roll any more. Each consumer has a
`ChunkPipeline` and replaces its list of wanted chunks as often as it likes; the render thread draws
the most urgent chunk one job at a time through the consumer's `RasterCache` and re-posts itself, so
urgency is decided afresh for every chunk, a chunk nobody wants any more drops out, and every consumer
on the machine gets a turn. The source plans its list every tick, on the graphics thread: what is on
the canvas now, then the strip from a little above the frame to four seconds of travel below it, each
chunk as urgent as it is near, then the frame one, two and four seconds out -- which is what catches a
card about to come up -- and, for a loop nearing the end of a pass, the opening of the next. A source
nobody is looking at asks only for what is on its canvas now.

The frames ahead are composed only for a roll that has something the strip cannot answer for: a
card, pages, or a divider that draws itself on (`needsLookahead`). `composeFrame` passes over a
layer that is wholly off the view without asking its pieces, and the canvas's own draw list is
composed once for a tick and the render that follows it (`liveList`), kept for as long as the
layout, the frame and the canvas height are what they were.

**Residency.** Textures are kept by chunk key rather than by layout, so a rebuilt roll finds every
section it did not change already on the GPU. A piece drawn in this frame goes up whatever the budget
says; anything ahead of need goes up until the video frame has spent half a megabyte on it -- many
lines, or one band of a panel -- per video frame, not per `video_render`, since a source in Studio
Mode, on a projector and in the multiview is rendered several times a frame. A texture nobody has wanted for two seconds is released.

Only a source something is showing is rendered, and every source is ticked -- a credit roll spends
nearly all of a broadcast in a scene nobody is in. So finished pictures are collected in `video_tick`
as well as in `video_render`, and a source that has not been rendered for two seconds lets go of
what it no longer wants from the tick, entering the graphics context only when there is something to
release. The pipeline also leaves out of a new list any chunk that is drawn and not yet collected:
a consumer that asks faster than it collects would otherwise have the same chunk drawn again on
every asking, and every answer kept.

A rebuilt layout is **staged**: it replaces the one on screen in the first frame where everything it
would show is resident, with a half-second backstop, so the frame it takes over in has nothing to
upload. If a frame is ever drawn before a picture it needs has arrived, the source draws without it and
logs once that rasterizing fell behind -- the failure mode of drawing on demand, made visible rather
than silent.

**Layout boxes.** The layout optionally collects the rectangle every section, content area, text
block, logo and bridge was placed in. They are collected in the measure pass, which each section goes
through exactly once, so they cannot disagree with what was painted. The designer draws them as its
overlay and uses them to select the section under a click; the source asks for none of them.

### Animated logos

A picture is rasterized once and moved; an animation is by definition not that. So an animated logo
is **not painted into the picture it sits in**. The spot it would have occupied is left empty and the
artwork is drawn over the picture afterwards, from a texture of its own:

```
RollLayout { layers, animatedLogos: [ {rect, animation, playback, shadowFrames, block} ] }
                 │                                 │
   pictures ─────┘                                 └──> one gs_texture per logo, rewritten on
   (as above)                                           frame change, drawn after its owner
```

A logo belongs either to the roll, when it sits in an ordinary section, or to a sticky block, when it
sits in one of the block's children; `block` says which. A logo in a block is drawn after the block's
picture, wherever the block is and at the block's opacity, so a card that fades up brings its artwork
up with it.

**The layout does not move.** An animated logo occupies exactly the box its first frame would
have occupied as a still, measured through the same `logoDrawSize` as everything else, so
swapping a PNG for a GIF of the same artwork changes nothing above or below it. `measure()` does
not decode animations at all — it has no cache to decode into and does not need one.

**Placements are collected in the measure pass**, which visits each section exactly once, so a
logo straddling a chunk boundary is reported once rather than once per chunk. A renderer built without
an animation cache — the test harness, `measure()` — draws every logo as a still, which is the
behavior the renderer has always had.

**Decoding is whole-file, up front.** `AnimatedLogoCache` decodes every frame once, scaled to
the height the logo is drawn at, and keeps them: playback becomes an index into an array rather
than a decoder running beside the compositor. That is the right trade for a logo and the wrong
one for an hour of video, so it is bounded — 1800 frames, 30 seconds, and a 256 MB backstop for
artwork whose `maxHeight` makes the first two meaningless. Past a cap the animation is truncated
and says so, and the designer surfaces that as an issue in its toolbar.

**One decoder, and it is Qt's.** GIF, APNG and animated WebP come through `QImageReader`, which
is what keeps preview and output identical for the formats logos arrive in, and what keeps the
plugin's dependencies to the ones OBS already guarantees a plugin: libobs and Qt.

Video — WebM, MP4 and the rest — is deliberately not decoded, and nothing here knows what a
video file is. Decoding one means libav, and a module that links libav is stamped with the exact
FFmpeg major it was built against while OBS ships its own and moves it between releases; the
release after a move, that stamp names a file the loader cannot find and the *whole module*
fails to load, credit rolls and all, over artwork nobody has to use. Working around that costs a
hand-written runtime loader, a version gate and a feature that switches itself off anyway. A
credit roll's logo is a bug, a wordmark or a short sting, and an animated WebP or GIF is what
that is. A video file dropped into a logo slot is therefore an unreadable picture like any
other: `LogoCache` says so in the OBS log and the slot draws its placeholder box.

**Shadows.** A soft shadow is three box blurs each way, and it is most of what a shadowed section
costs to rasterize. The passes go between the image and one scratch buffer, the pass down the
columns is walked a row at a time, and the division is a multiplication by the span's reciprocal --
all of it exact, and held to the first implementation bit for bit by the `blur_exact` suite.

A logo's drop shadow is the same shadow in every frame for any artwork that keeps
its silhouette, which is most of it, so by default the strip bakes the first frame's shadow
behind the hole and the animation plays on top of it — one blur per rebuild, none per frame.
Artwork that changes shape can opt into `animatedShadow`, and then the blur is run for every
frame *at rebuild time* on the render thread and carried in the placement, because a blur is the
most expensive thing in this renderer and the compositor is the last place to put one.

**Playback** is per logo: loop or play once, start with the roll or when the logo scrolls into
frame, and a speed multiplier. How far into its playback a logo is comes from the timeline, in roll
time: a paused roll is a still frame, a loop starts every animation over with every pass, and a roll
parked in manual scroll shows the frame its position corresponds to. A logo in the roll stands still
once the roll has finished, as the roll does; one on a card goes on playing for as long as the card is
up, which is where a moving logo is meant to be seen. The frame showing at a given point comes from
`logoFrameAt`, shared by the source and the designer's preview so the two cannot disagree about what a
speed multiplier or a play-once means.

### Sticky ending blocks

A roll scrolls past. What it could not do is hold: a closing card that stays on the frame while the
last of the credits runs up behind it, and then ends the roll when it has been up long enough.

A block may sit inside a group, a row or another block. Its placement records the block it rides
in (`StickyBlockPlacement::parent`), the section it was laid out from and the frame it was laid out
in, and the timeline carries a nested block with its parent (`carrierTopAt`) until it reaches a pin
of its own: a parent that pins short of that holds the child where it rests, and lets it go on up
when the parent is released. A block inside one that is not up is not up, and fades with it.

`StickyBlock` is a section that holds other sections (`children`). It is laid into the roll like any other section and takes exactly the room its content would
have taken inline, so nothing above or below it moves for the feature, and it travels up with the
roll until its slot reaches the anchor. Then it detaches.

**It is not painted into the strip.** The strip is one tall picture that scrolls, and a thing that
stops scrolling while the rest of it carries on cannot be part of that picture — so the slot is
left empty and the block is carried out on the `Strip` as a `StickyBlockPlacement`: a picture of its
own, drawn over the tiles by whoever composites. The same bargain an animated logo strikes, and for
the same reason. The empty slot goes on scrolling after the block has left it, which is what keeps
the content either side of it where it was.

**The pin is a pair of points.** `stickyAnchor` says which part of the block — its top edge, its
middle, its bottom — and `stickyCanvasPosition` where down the canvas that part lands, with
`stickyOffset` as a nudge in pixels. "The middle of the block, halfway down the frame" needs both
halves, and a single number could only ever express one of them. The share is of the canvas height
rather than a pixel offset, so a roll pins where it was meant to after a canvas resize.

**When it arrives is a setting too.** `stickyEntrance` is `WithRoll` — travel up with the credits
and stop at the pin, which is what a block has always done — or `AfterRoll`: not on screen at all
until the rest of the roll has gone off the top, and then fade up in place over `stickyFadeIn`
seconds. A beat of empty frame and then a card, which is the "X will return" ending. The layout is
identical either way; all that changes is whether the block is drawn while its slot is going past,
so turning the entrance around moves nothing above or below it.

"The rest of the roll" means the strip's last *drawn* pixel — `stripHeight` less `leadOut`, because
lead-out is blank and nobody watching counts it as the roll — and it means the other blocks too: a
block that waits also waits for any block still on the frame, since back-to-back cards are what the
entrance is for and one fading up through another on its way out is not that. Two cards that both
wait come up one after the other, in order: the first one up is on the frame by the time the second is
asked.

**What happens at the end of the hold is a setting**, because it answers two independent questions:
does the block leave, and what does its hold ending mean for the roll. `EndAtHold` stays put and
ends the roll; `ResumeThenEnd` climbs off the top and ends the roll once it has taken the last of
itself with it; `ResumeEndAtHold` leaves but ends the roll at the hold; `ResumeOnly` leaves and ends
nothing, which is what lets one card follow another — a thank-you that moves off, and a second block
that fades up behind it. `stickyHoldForever` holds until something else stops the roll, and the
designer says as much beside the release rather than leaving a roll with no end to be discovered on
air.

**The timeline decides all of it.** `RollTimeline` simulates the blocks once per layout, event by
event -- a block reaching its pin, a fade finishing, a hold running out, a block leaving the frame, the
roll clearing it, the roll finishing -- and records when each happens. Every frame is then a
comparison against those times, with nothing carried from one frame to the next. Where a block is
*drawn* is the lower of its natural position and its pinned one until it is let go -- one expression
rather than two branches -- and it climbs off at the scroll speed from the moment it is.

The rules: a hold counts down only while the roll runs, so once the roll has finished a block still
holding holds for good and a card still waiting never comes up; a fade or a climb already under way
carries on after the finish, because a card frozen half off the top is the one thing worse than one
that never left; and the roll finishes when a block's release says its hold or its exit is the end, or
once the strip has traveled all the way with no block still holding it open. A loop never finishes.

**"Off screen" is the picture, not the slot.** The slot is where the block belongs; the picture is
what is actually on the frame, and it is `margin` taller at each end. A release that waits for the
block to leave has to wait for the whole picture, or the roll ends over the top of a card still
showing the last band of its own backdrop.

**Parked is a position, not a history.** Under manual scroll a block is pinned where the position puts
it, a card that waits is up if the roll has gone by and nothing is in the way, holds never run out and
fades are always complete -- the same position always shows the same frame, whichever way it was
dragged to.

**A block's panel is painted into its own picture** rather than drawn as a quad behind it. libobs
draws solids and textures from different effects, and starting a second one inside the pass that is
drawing the strip is not something to do for a shape the rasterizer can fill for nothing at rebuild
time. The picture is grown by a margin at each end for it, and for whatever the children paint
outside their own boxes — unlike the strip, there is no neighboring tile here to catch a shadow.

The panel itself is the ordinary `BackgroundSlot::Section` one every type carries (see *Backgrounds*
above); a block simply cannot use the pre-switch paint site the other types do, because it leaves a
hole in the strip rather than drawing into it, and a panel painted there would be a card hanging in
the roll where the block used to be. It replaced a `stickyBackdrop`/`Color`/`Padding` trio that was
this feature in miniature for one section type — a flat color and a padding, with no corners, no
gradient, no image and no preset behind it.

A block spans the canvas: `sectionWidth`, `sectionAlign` and `marginX` are ignored for it, because
what it holds is whole sections and each of them carries a box of its own. Two nested shares of the
width would be two settings for one thing, and the inner one can already say everything the outer
one could.

In the designer a block's children are indented under it in the section list, and a drag decides
its container by the row it lands under: drop something beneath a block or one of its rows and it
joins the block, drop it anywhere else and it is top-level. That is one gesture for putting a
section in and taking it back out, rather than a second one to learn. A list that is no longer flat
means every operation on the selected row goes through a `SectionPath` rather than an index. The
preview draws a block back into its slot rather than where it will pin: the pane is the roll end to
end, and a card floating over an unrelated part of it with a hole left where it belongs would agree
with nothing else on screen.

**Scrolling.** The strip's top edge sits one canvas-height below the top of the frame at roll time
0 and travels upward at the scroll speed, so the roll enters from the bottom. Total travel is
`canvasHeight + stripHeight`; `leadIn`/`leadOut` are part of the strip as blank space at its top and
bottom.

Roll time advances by the **video's own frame interval**, not by the gap `video_tick` reports. That
gap is wall-clock and jitters — a percent or two either side of the interval on an idle machine, more
when anything else on the system takes a moment — while frames are composited on a fixed cadence
regardless. Feeding the measured gap straight in moves the roll a slightly different distance in each
equally-spaced frame, and on a page of type that reads as the roll catching. A gap close enough to the
interval to be that jitter is therefore taken *as* the interval; one well outside the band is a real
stall — a dropped frame, a scene collection loading — and is used as measured.

**Changing the speed keeps the roll in place.** Speed is a playback setting, so changing it builds a
new timeline for the same layout rather than a new layout, and roll time is rescaled so the strip is
where it was. A content edit is different: the position no longer means anything in new content, so a
running roll starts again.

**Manual scrolling.** `manualScroll` parks the roll at `scrollPosition` instead of playing it. The
position is a **share of the full travel**, not a pixel offset and not a number of seconds: pixels
would be re-scaled by every content edit, and seconds would move under a change of scroll speed. It is
re-applied every tick, because a rebuild finishing or a canvas resize changes the travel underneath it.
Nothing advances while it is on, so the roll cannot finish and the ending action cannot fire. It saves
with the scene collection like every other setting, and the properties window warns beside the slider
that a roll left parked will not move on air.

**Clipping.** Rather than a scissor rect — which lives in screen space and would fight the scene
item's transform — every draw is cut to the canvas by the compositor and drawn as a quad built vertex
by vertex. The scroll position is fractional and `gs_draw_sprite_subregion` takes whole texels, so a
picture cut with it would end short of the canvas edge by the fraction dropped -- a sliver content
appears to pop through rather than slide into. Four vertices carrying the fraction in both positions
and texture coordinates land the edge exactly.

## Threading

- **Graphics thread** owns `document`, playback, the timeline, every texture and drawing. libobs
  defers `update()` for video sources to the graphics thread, so the document has exactly one writer.
  `video_tick` advances roll time and plans which pictures are wanted; `video_render` uploads them and
  draws.
- **Render thread** owns rasterization. One thread, shared by every source and every open designer
  window, with two lanes: a source's pictures run ahead of layouts, designer work and the library
  poll, and within a lane jobs run in the order posted. Jobs are small -- one layout, one chunk -- so a
  live picture never waits behind much. It runs a step below normal priority (below normal on
  Windows, utility QoS on macOS, nice 5 on Linux), because nothing waits on it frame by frame and the
  graphics and encoder threads do.
- **UI thread** owns the widgets. A finished layout or picture comes back to it through
  `QMetaObject::invokeMethod(qApp, …, Qt::QueuedConnection)`.
- **Any thread** may touch playback state — hotkeys and proc handlers arrive on the UI thread, the
  websocket vendor on its own, `video_tick` on the graphics thread — so phase, roll time, the pause
  flag and the finish sit behind `stateMutex`.

Painting off the GUI thread is sound because the paint device is a `QImage`, which is the case Qt
supports; `QFontMetrics`, `QTextLayout` and `QImageReader` come along with it.

**Lifetimes across the handoff.** A layout job holds a weak source reference and upgrades it before
touching anything; a successful upgrade means `destroy()` cannot be running. A `ChunkPipeline` is held
by `shared_ptr` and reached from its jobs through a weak one, so a consumer that goes away with work
still queued simply stops getting answers. A designer job holds a shared `PreviewSink` whose pointer
the dialog's destructor clears.

**Cancellation.** Every edit bumps a generation. A layout in flight compares it against the number it
was started for between sections and gives up on an edit that has been overtaken, and the edit that
overtook it is laid out next. A picture nobody wants any more is never drawn, because the wanted list
is replaced rather than appended to.

The caches -- logos, animations, rasterized chunks -- are only ever touched from render jobs, which
run one at a time, so none of them needs a lock. The source and each designer window own their own.

The chunk cache is bounded by bytes. The logo and animation caches are keyed by file and height and
are bounded by use instead: each finished layout ends a generation (`endGeneration`), and a decode
nothing has asked for through two of them is dropped at the third. Without that, every height a logo
was dragged through stayed decoded -- for an animation, every frame of it at every height -- for as
long as the source or the window lived.

Decoded animation frames do cross threads -- from the render thread that decoded them to the graphics
thread that uploads them -- as a `shared_ptr<const LogoAnimation>` carried in the layout. Const because
two threads read it; shared because the artwork outlives the job that decoded it.

`StyleLibrary` is the one genuinely shared thing, since a machine has one of it. Its own mutex covers
every accessor, and the `stat` its poll makes is taken outside that mutex. The render path never
touches it: a library change is folded into the document by `refreshLinkedPresets()` on the thread
that owns the document. The one member read without the mutex is `serial()`, an atomic bumped last by
whoever changed the library, which is what a source's tick compares once a frame.

`obs_module_unload` calls `stopRenderThread()`, which discards queued jobs, waits for the one running,
and joins — nothing is left executing code in a module about to be unmapped.

## Ending actions

One action per source, selected by type, plus a delay. Whatever is selected — including
`None` — the source also emits:

- `credits_finished(ptr source)` on the source's own signal handler, and
- `closing_time_finished(ptr source)` on the global signal handler, so a script can listen
  in one place for any roll finishing.

Loop and ending actions are mutually exclusive by construction: a looping roll never
reaches the finished phase.

`HideSelf` walks **every** scene rather than the current one, hiding each item backed by the
source. That is what makes it work for the arrangements people actually build: a roll parked
in a nested scene, or the same source placed in several scenes at once. Nesting needs no
special handling — a nested scene is itself a scene in that walk — and groups recurse
through the item callback.

`FireHotkey` works by looking the hotkey up by its registration name (plus the registering
source's name, for source hotkeys, since names like "Show"/"Hide" repeat) and calling
`obs_hotkey_trigger_routed_callback`. The OBS frontend enables callback rerouting, so this
is the supported way to make a hotkey fire from code. Both the press and the release edge
are delivered, because toggle-style hotkeys act on one and reset on the other.

`SetSourceVisible` shows, hides or toggles every scene item backed by a named source — in one
named scene, or in every scene when none is named, walking groups the way `HideSelf` does. It is
what "a background becomes active" means in OBS's own terms.

### Action sections

The ending action answers "what happens when the roll is over". An `Action` section answers the
same question for any point in the middle of it: a marker placed between two sections that runs a
list of actions — the very `EndingActionConfig` the ending action is, so anything one can do the
other can — when it crosses a line on the canvas.

**It takes no room.** `layoutSection` returns zero for the type before anything is measured, padding
included, and the layered renderer makes no picture for it. Dropping a marker into a finished roll
moves nothing and changes how long the roll runs by nothing, which is the promise that makes it
safe to add one after a roll has been timed. The layout reports it as an `ActionCuePlacement` — its
place in the strip, its line, a copy of its actions — collected in the measure pass like blocks and
animated logos, and as a zero-height `LayoutBox::Kind::Action` for the overlay. The designer's
preview draws every marker as a labeled dashed line whether the overlay is on or not, since a
marker draws nothing into the roll and would otherwise be invisible there.

**The line is a share of the canvas height**, `actionLine`, 1.0 at the bottom edge — the default,
which is "as it comes into frame" — and 0.0 at the top. A share for the reason a sticky block's pin
is one: it means the same place after a canvas resize.

**When it fires is the timeline's to say.** `RollTimeline::cueTimes()` is the roll time each marker
first reaches its line coming up from below. In the roll that is a straight line in time, and a
marker the strip stops short of — because a block ended the roll first — never fires. A marker
inside a sticky block travels with the block: it crosses on the way up if the pin leaves it past
the line, as the card comes up if the card waited for the roll and appears already past it, and
otherwise only once the card is let go — never, for one that holds forever. A block that holds
nothing but markers has no slot and is never placed, so its markers go with the roll from where the
block was.

**An action is a moment in roll time**: its marker's crossing plus its own delay. The delay is roll
time rather than wall time, so pausing the roll holds pending actions back with it, and a delay past
the end of the roll still lands because roll time keeps running after the finish. Each tick the
source asks `RollTimeline::sweep` which of those moments the clock passed over since the last one
and runs them in the order they fell due. Nothing is stateful beyond the one number saying how far
the actions have been run up to, so a pause, a stall or a speed change (the number is rebased with
roll time) cannot run an action twice or skip one. A roll parked under manual scroll runs nothing,
and neither does the designer's preview.

**What a restart puts back.** Filter and visibility changes are recorded in an `ActionJournal` as
they are made — on the UI thread, by the action itself, since only it knows the state just before
it — and reverted, newest first, whenever the roll goes back to its start: a restart, a re-arm
after an edit or a show, a reset on hide, and each wrap of a loop, before the new pass runs
anything. The revert is queued onto the same UI task queue the actions run from, so it can never
overtake an action already waiting there. Scene switches, hotkeys and stopping outputs cannot be
undone and are not. `HideSelf` is deliberately left out too: a roll that starts on show is reset by
being hidden, and a revert that showed it again would start it straight back into the action that
hid it.

An edit to an Action section is a content edit like any other — it lays the roll out again and a
running roll starts over, putting back what it had changed. The layout for the edit lands a moment
after the re-arm, and anything due in that moment is caught up on the next tick rather than skipped.

### Closing Gallery

`closing_time_gallery` is a second source: a list of images and videos that shows nothing until an
item is cued, modelled on Sponsor-Integration's Picture Gallery with the rotation taken out.

**A cue is an action type, not a section type.** `EndingActionType::GalleryCue` names a gallery, a
command (`show`, `next`, `clear`), an item and how it leaves. That gives it the marker's line, the
roll-time delay and the restart revert for nothing, and lets the ending action cue a gallery too. A
section type of its own would have been the same marker with one action hard-wired into it.

**The action and the source only meet through procs.** `EndingAction.cpp` looks the source up by
name and calls the proc the command names; the editor asks `items` for the picker. `model/` and
`ui/` therefore know the gallery's id (`kGallerySourceId`) and nothing else about it, and a script
has exactly the surface the roll has. A cue is journaled as `ActionJournal::Entry::Kind::Gallery`
and put back by `clear(cut = true)`: emptied at once, with `next` counting from the top again.

**Two private transitions, Show and Hide**, each Cut, Fade or a copy of a scene transition from the
frontend. One is on screen at a time; a cue that needs the other hands it what the first is showing
(`Gallery::go`) before starting it. Both are active children for the gallery's whole life, so an
item passed between them never drops to zero activations. The frontend's transition list may only
be read on the UI thread and `update` can come from anywhere, so (re)making the transitions is a
task queued there (`queueSync`), re-run when the list changes, when loading finishes -- sources load
before scene transitions -- and when the copied transition is edited. A copy is remade only when the
transition's id or settings moved, since remaking a stinger reopens its video.

**An item is a private `image_source` or `ffmpeg_source`** created by the cue and owned by the
transition drawing it; the gallery keeps a reference only to ask a video where it is. Videos are
made with `restart_on_activate` off, so they play from the cue rather than from an activation.
Leaving by itself is decided in `video_tick`: an image after its time, a video when its state says
it ended -- or a Hide's length before that, where the duration is known, so the fade lands on the
last frame.

**Audio.** `OBS_SOURCE_COMPOSITE` and `OBS_SOURCE_AUDIO` are mutually exclusive, and only the second
puts a source in the mixer. So the gallery is a plain audio source: a video item is given no mixers,
its decoded samples are tapped with an audio capture callback, scaled by a gain that ramps with the
Show and Hide durations, and passed on through `obs_source_output_audio`. A stinger's own sound is
not carried.

Two videos are heard at once during a replacement: the one up, and the one it replaced fading out
under it (which is also what a video replaced by an image does). Their chunks arrive on separate
threads and on separate grids, so each is queued and what both have is summed. Three things keep
that from costing latency. A stream waits for the other only while the other is delivering -- it has
samples queued, or sent some within 50 ms -- so a video on its own passes straight through with
nothing queued. The sum goes out under the newer video's timestamps, so its sound stays against its
picture however the older one's chunks fall. And the wait is bounded: during a crossfade the newer
video is held for less than one of the older one's chunks (about 21 ms of AAC at 48 kHz), and what is
left queued when the fade ends goes out with the next chunk. `audioMutex` is a leaf, and a callback is
always removed outside it, since the audio thread may be holding the child's callback lock while it
waits.

## Designer window

Three panes in a splitter: section list, editor for the selected section, live preview.

Ownership is split cleanly with the properties dialog — **the designer owns content
(sections and style presets), the properties dialog owns canvas, playback and the ending
action**. On Apply, the designer re-reads the live settings and writes back only its own
half, so edits made in the properties window while the designer was open are not clobbered.

The editor pane opens widest of the three, because it is where a roll is actually built and the
one carrying tables whose columns have to be read across; the list needs only enough width for a
section's label and the preview only enough to show the shape of the roll. Either of those two
folds away to a button in its own header rather than to a splitter drag. Dragging a pane shut is
easy to do by accident and leaves nothing on screen saying how to undo it, so the splitter no
longer collapses its children at all: the button is the one way in, and because it stays put when
the pane folds, the one way back out. What a folded pane gives up, and takes back, is the editor's
share in the middle — each pane remembers its own width rather than a snapshot of the whole
splitter, so folding one while the other is folded cannot hand the second one the first one's
folded width when it is opened again.

The editor keeps one widget set and hides the rows that do not apply to the selected type
(`QFormLayout::setRowVisible`, Qt 6.4+) rather than rebuilding, which keeps focus and scroll
position stable while clicking down the section list.

**The picker asks three easy questions rather than one hard one.** Thirty-odd types in one list is
every shape the roll can hold and no way to find the one wanted, because they are not thirty
different things: they are two headings, a list, a bridged row and a few others, crossed with
whether a subtitle is stacked under it, whether a logo sits beside it, what a list holds and how
many columns it runs over. So the picker offers the base types with those switches beside it, and
the switches *are* the model: the editor builds a `SectionShape` from them and `typeOf` names it
(`composedType`), `baseTypeOf` says which base a shape is shown under. Nothing about persistence
changes: the document still carries a type id per section.

**Plain rows are bound to the schema.** A spin box, check box or combo that is nothing but a widget
over one field is listed once, by the field's key (`boundRows`). Showing a section, reading it back
and deciding whether the row applies are three loops over that list: the value goes through
`Field::get`/`set`, and visibility is the field's own `uses` predicate asked of the section as the
editor currently has it. Rows with behavior of their own -- the text boxes, the logo pickers, the
bridge art that changes what other rows mean -- are still written by hand.

**The settings are dealt out into four tabs rather than stacked in one column** — *Content*,
*Layout*, *Style*, *Background* (`EditorTab`). Fifteen groups one under the next was everything
about a section at once in a pane a third of a window wide; folding the groups away made the column
shorter without making it any less of a column, and somebody working on the words still scrolled
past the geometry to reach them. The four are the jobs somebody sits down to do — fill the section
in, place it, ink it, put something behind it — and each is a whole answer on its own. The document
is untouched by this: a tab is where a control is drawn and nothing else.

*Content* holds what the section says, and the tables it says it through: the entry table for a
list, the divider editor for a divider (a divider has no words of its own, so its figure *is* its
content, and its Content tab holds that alone). *Layout* holds the type's own settings and the
placement rows. *Style* holds the up-to-five `StyleEditor`s. *Background* holds the eight panel
slots.

**The type picker, the label and the visible box stay above the tab strip.** They are not settings
of any one job: the type decides what every tab holds, and the name is how the section is found
again in the list. A reader who had to leave the tab they were working in to flip one of them would
lose their place to change something that governs all of them.

**Each tab scrolls on its own**, so the header and the strip cannot be scrolled off the top and
each page keeps the place it was left at — going back to *Style* should be going back to where you
were in it. That is why the designer adds the editor straight to the splitter rather than wrapping
it in a `QScrollArea` as it used to: the scrolling moved inside, one area per page.

**A tab with nothing on it goes away.** A Spacer has no words, no styles and no panels, so three of
the four would otherwise be empty panes inviting the reader to look for settings that are not
there. Asked of the groups on each page rather than of the section type — `applyTypeVisibility` has
just settled what applies, and counting what it left on screen cannot disagree with it the way a
second list of conditions could. It asks `isHidden` rather than `isVisible`, because the page of a
tab nobody is looking at is itself hidden and everything on it would otherwise answer no. The tab
the reader chose is remembered rather than forced: a tab going away under them takes the selection
with it, and `desiredTab` is what brings them back to it once the next section has one again, while
`restoringTab` keeps that shuffle from being read as a choice of theirs.

**Within a tab the rows are still gathered into named groups that fold away** — *Content
Properties*, the type's own settings, *Canvas Placement* — with the middle one titled after
the type in it, since "Bridge settings" and "Divider settings" are never on screen at once. A
`CollapsibleGroup` rather than a checkable `QGroupBox`: a checkbox on a group reads as switching the
group *off*, which is what the checkable groups already in this editor mean. A group whose every row
is hidden goes away with them, which is asked of the layout rather than of the widgets in it — a
child of a window that has not been shown yet reads as hidden whether or not anything hid it.

**The style groups fold away too, and the two that switch off carry both controls in one header.**
A `StyleEditor` is the tallest thing in the pane — a font, a size, a fill with its stops, an
outline, a shadow, an alignment — and a bridged row with subtitles stacks five of them one under the
next, which is the length that made the editor feel endless before they had a tab of their own. So
`CollapsibleGroup` grew the checkbox it was originally written to avoid: it sits *beside* the
title rather than replacing the disclosure triangle, and the two readings stay apart — the checkbox
says whether the style applies, the triangle says whether it is on screen, and neither moves the
other. A group switched off grays its settings where they are rather than hiding them, exactly as
the checkable `QGroupBox` it replaces did: taking them away at the moment somebody is deciding
whether they want them is the opposite of helpful. They have separate signals (`toggled`,
`expandedChanged`) so that tidying the pane never marks the document dirty.

**Every group opens folded, and every setting a type has applies is inside one of them.** There was
a switch here that held the rarely-reached settings back until they were asked for, and the tabs
made it redundant: once the pane is four pages of named groups rather than one column of forty rows,
the thing that overwhelmed a reader is already gone, and a second axis of hiding only means a
setting somebody can see the name of but not find. A group's fold is per group and per window, and
`CollapsibleGroup` now starts folded, so a tab opens as a table of contents for what the selected
type offers and stays however the reader left it while they work down the section list. That is the
fold arrow only: a checkable group's checkbox is still a document setting, and starting folded says
nothing about whether the settings inside apply. `setRowVisible` is now the type's answer and
nothing else's.

Because the entry table's columns follow the type, changing the type takes the entries out through
the old columns and puts them back through the new ones (`relayoutEntryTable`). Rebuilding without
that left an empty table for the next read to believe, which threw a cast list away on a change of
type — the one thing changing a type is documented never to do. The columns are also what the
bridged row's *subtitles* switch adds and takes away, so the editor remembers the answer the table
was built with (`tableType`, `tableRowSubtitles`) and reads through that rather than through the
switch: the same cell means a different field on each side of the rebuild, and reading a two-column
table as a four-column one put every row's right-hand name into the left-hand subtitle the moment
subtitles were switched on. Each tab's page ends in a trailing spacer that takes whatever height is
left over: a `QVBoxLayout` with nothing to give its slack to shares it out between the items it
has, which spread a short type's handful of rows down the page with gaps between them. Whichever
table the *Content* page is showing is the one thing on it worth growing, so it takes that page's
slack instead whenever the selected type has one, and asks for enough height to read a run of
entries at a glance.

**The section list is a tree over the document.** `SectionTreeModel` is a `QAbstractItemModel`
whose rows are the document's sections and whose children are `Section::children`, shown in a
`QTreeView` through a `QSortFilterProxyModel` that is the filter box. It holds no sections of its
own, so there is still one order and it is the document's; what the tree brings is the indentation,
the fold arrows and the drop positions that were once drawn and worked out by hand. An index
carries the *path* of what holds its row, never a pointer to it: the sections are implicitly shared
with every undo step, and the first edit after a snapshot moves them all.

Every change of shape is a model reset, a move included. A path is a section's place rather than
its identity, so there is nothing to tell a view which of its rows a moved container's children
became, and the designer has to be able to put the selection and the folds back from the document
for an undo step anyway — so that is what it does after each one (`refreshSectionList`,
`syncFolds`). The fold therefore still lives on the section (`Section::childrenCollapsed`),
deliberately neither saved nor loaded: it is view state like a settings group's fold, but keeping it
on the section is what carries it through a move, a duplicate and an undo step. The tree reports a
fold and the dialog writes it down; a filter opens whatever it finds, and nothing folded while one
is up is remembered. A selection folded away moves up to the container that folded it, since the
editor must never be working on a row the list is not showing.

The model is under `ui/` but includes none of it, and carries no `Q_OBJECT`, so the offscreen
harness compiles it directly and runs Qt's model tester over it. The two things it would have
signalled are plain callbacks instead: `aboutToMove`, where the dialog takes the undo step for a
move whoever started it, and `moved`. The one click the tree knows nothing about, the eye, is caught
in `SectionTreeView::mousePressEvent` — a press is where a drag starts, so there is nothing later
to ask.

**A table can be taken out into a window of its own.** The editor pane is a third of a designer
wide and a cast list is two hundred rows long, so the entry table carries a *Bigger...* button that opens the table itself — reparented into a modal
dialog sized to most of the screen, then put back where it came from when the dialog closes. The
widget moves rather than a copy of it: every signal, selection and half-typed cell stays exactly as
it was, where a second table filled from the first would have to be kept in step and would hand
back stale rows the moment it was not. Nothing about the edit path changes, so what is typed in the
window is in the section as it is typed, undo steps and preview refreshes included.

The same rule reaches past the form rows: *Set Logo* is hidden for the types whose entries are
lines of text rather than paths, and a logo list hands its width to the path column instead of to
the three-digit pixel height beside it. The gradient stop table sizes itself the same way, from
the stops it actually holds up to a cap, rather than at a fixed height that turned every sweep
past four stops into a four-row window and gave a two-stop one empty rows it had no use for.

Within that table a row is sized from the **position spin box** and nothing else, and the color
swatch beside it takes whatever height the row comes out at. A push button asks for more height
than a spin box — several pixels more under the themes OBS ships — and sizing the row against
the taller of the two made every row taller than the value it exists to sit beside, which cost a
stop or two off the bottom of the table and gained nothing that was any easier to read. The
position column is sized from that spin box too: `resizeColumnToContents` measures items, and
every cell here holds a widget instead, so the column was coming out the width of its own header
and clipping the value it was showing.

Preview re-renders are debounced by
250 ms so typing does not re-rasterize the strip on every keystroke, and the render itself
happens off-thread, so even a roll that takes seconds to rasterize leaves the window usable.

Sections reorder by drag-and-drop as well as by the move buttons, and both are the model's
`moveRows`. A drop between two rows lands there, in whatever holds them; a drop on a container goes
to the end of what it holds. `canMove` is the one place that says no: only a container holds
sections, nothing goes inside itself, and nothing goes deeper than `kMaxSectionDepth`. The drop is
never reported to the view as done, because a view told a move succeeded removes the row it dragged.

**Undo** is a stack of whole-document snapshots covering exactly what the designer owns:
sections and style presets. Snapshots rather than command objects because a document is a
handful of kilobytes of implicitly shared containers and no edit here would meaningfully
compress into a command. Structural edits take a step each; runs of small edits (typing a
title, dragging a spinbox) coalesce into one step that closes on the next selection change,
the next structural edit, or 900 ms of quiet. Undo/redo take Ctrl+Z and Ctrl+Shift+Z away
from the text fields' own undo, deliberately: one stack that restores the whole section
beats two that disagree about what the last change was.

One window per source, tracked in a registry keyed by source pointer. Because sources are
destroyed on the graphics thread, `closeDesignerFor` queues the close onto the UI thread and
only acts once the dialog's weak reference has actually expired — which also covers a later
source reusing the same address.

### Ways in

The properties window's button was the only way to reach the designer, which meant opening — and
then closing — a window that has nothing to do with what is being edited. There are now three:

| | |
|---|---|
| The properties window's button | the original, unchanged |
| **Tools ▸ Credits Designer** | a submenu of every roll in the collection, by name |
| A **per-source hotkey** | `ClosingTime.Designer`, alongside start/pause/restart |

The Tools entry is a submenu rather than something to click, built through
`obs_frontend_add_tools_menu_qaction` so a `QMenu` can be hung off the action. Picking a name
opens that roll's designer, and the list covers the whole scene collection rather than the
current scene: `obs_enum_sources` walks the collection's inputs, so a roll parked in a scene the
user is not looking at is one hover away rather than unreachable without switching scenes first.
A modal picker would have done the same job and been a worse way to do it — a list of names is a
menu's own work.

The list is rebuilt on `aboutToShow`, which is what keeps it in step with sources being added,
renamed and removed without anything having to watch for any of that, and entries hold **weak**
references, so a roll deleted while the menu happens to be open opens nothing rather than being
kept alive by the menu holding it. It is also filled once at registration, even though nothing is
loaded that early: the macOS menu bar draws an empty submenu as an unusable one, and the
"no sources" placeholder is enough to keep it a submenu until the first hover replaces it.

**Tools ▸ Credits Style Library** is a plain action beside it, opening the library manager on no
document at all. The library belongs to the machine rather than to any one roll, so renaming or
throwing away a shared style should not require finding a source and opening its designer first.
From inside the designer the same window opens on the document, which is what adds the left-hand
list and the traffic between the two.

The source's own **Interact** button was considered and left alone. `OBS_SOURCE_INTERACTION` is
what puts one there, but the button belongs to the frontend: it opens OBS's interaction window,
and no plugin hook exists to put a different window there instead. The nearest thing available is
to open the designer from the focus event that window raises as it appears — which leaves the
interaction window sitting open behind it, with no way for the plugin to close it. A stray window
nobody asked for is a worse trade than one menu entry.

The hotkey arrives on the hotkey thread, and a window can only be opened on the UI one, so it
goes through `openDesignerForAsync`, which queues onto the UI thread holding a weak reference. A
source destroyed between the two ends of that queue makes the task a no-op rather than a crash.

### Preview

The preview pane is the whole roll end to end, at whatever scale fits the canvas across it, with
the wheel moving through it. The dashed frame is the canvas: one screenful, held at the top of
the pane, so the roll runs up through it the way it will on air, and everything below the frame
is dimmed as content that has not reached the screen yet.

Scrolling therefore stops when the last pixel of the roll reaches the **bottom of that frame**,
not the bottom of the pane. The frame is the only part of the pane that says anything about what
goes to air; stopping at the pane's own edge left the end of the roll parked in the dimmed run
below it and refused to bring it any further, so the closing sections could be looked at but
never seen in the frame they are being designed for — and a roll shorter than the pane could not
be scrolled at all.

**Animated logos in the preview.** The strip the preview draws has the same holes the source's
does, so the pane composites the animated logos into them itself, from the placements the strip
carries. With **Play animations** off — the default — every one of them shows its first frame,
which is the frame the layout was measured from. With it on, the pane runs a repaint timer and
looks each frame up from one elapsed clock, honoring loop, speed and play-once.

Off by default for the same reason the layout overlay is: this pane is what a roll is written in,
and something moving in the corner of it while a name is being typed is a distraction rather than
a feature. `startOnEnter` has no meaning here — nothing is scrolling — so it is ignored rather
than leaving an animation held off until a logo enters a frame it will never enter.

### Layout overlay

A checkbox under the preview draws the layout's own rectangles over the roll: each section's
box, the content area left inside its margins and padding, and every block of text, logo and
bridge placed within it. It is the answer to "why is this section *there*" — a section box that
turns out to be half the canvas, or a text column that turns out to be the width of its own
words rather than the width of the section, names the setting responsible immediately, where the
rendered pixels alone only show the result.

It is a debugging view rather than part of the design, so it says as much as it can while
getting in the way as little as it can: hairlines rather than fills, the section box dashed and
the content area dotted so both read as bounds rather than as something drawn, and everything
outside the selected section dimmed to a quarter strength. The boxes come back with **every**
preview render rather than only while the overlay is showing, which is what lets it be switched
on over the strip already on screen instead of waiting on a rebuild; the cost is a handful of
rectangles per section against a full rasterization.

Both halves of the framing below are corrections to an outline that had stopped saying anything. The strip
was drawn edge to edge, which put the canvas's left and right edges exactly on the pane's own
border — an outline with nothing on the far side of it to mark it off against — and the dimming
is what makes the frame's bottom edge a boundary rather than a line lying across the middle of
the roll for no visible reason. The scale now comes from the canvas's width rather than the
pane's, and the few pixels of surround that buys is the whole difference between a frame around
the canvas and a border around a pane.

### Controls on a list

The section list's own controls, and the entry table's, are the compact buttons OBS uses for the
same job: a square carrying a glyph or an arrow, with the word it used to show moved to its
tooltip (`ui/ToolButtons.hpp`). That is a legibility decision second and a width decision first —
five labeled buttons held the section pane open at over 400 px whether or not the user had any
use for the space, and a splitter cannot be dragged past what the widgets underneath it demand.
The same row of glyphs comes to under half of that, so the pane now goes as narrow as the list
itself is useful at. Duplicate keeps its word: no glyph says it without a theme icon behind it.

A color swatch is **painted**, not set as a stylesheet background. A stylesheet does not stop at
the widget it is set on — it reaches everything beneath that widget in the object tree, and a
dialog parented to a widget is beneath it for styling as much as for stacking, so the color
dialog these buttons open was being painted in the very color it had been opened to change.
Painting the swatch and hanging the dialog off the window rather than the button leaves nothing
to cascade, and a painted rectangle has no fixed resolution to lose at high DPI, which was the
reason a stylesheet was preferred to an icon in the first place.

## CSV import

`parseCsv` handles quoted fields, doubled quotes, embedded newlines, and LF/CRLF/CR line
endings. `guessDelimiter` scores comma/tab/semicolon/pipe by how many rows agree on the most
common column count, weighted by that count, so a separator that never actually splits
anything loses to one that yields a consistent table.

The dialog offers the fields that make sense for the target section type — left/right for
Bridged, title/subtitle for a title/subtitle list, path/height for logo lists, text otherwise
— defaulting to mapping columns onto those fields in order. The two-text types share one
branch off `sectionUsesSecondaryText` and differ only in what the fields are called, which is
what makes a spreadsheet of roles and names import into either shape unchanged. Import
replaces or appends, per a checkbox.

**A list is bound to its source.** What an import leaves on the section is a `ListBinding`: the
source, how each column is read, whether the first row is a header, and whether to read it again
each time the roll starts. The entries the section holds are the last rows the source gave, saved
with the roll -- so a roll draws the same with the sheet unreachable, and reading the source is
never on the path to a frame. A source is one of three things:

- a file, or an http(s) address (`readListSource`, `util/ListSource`); a Google Sheets link is
  rewritten to the sheet's CSV export. Read by **Re-sync** in the designer (on the UI thread, behind
  the button the user pressed), by the `RefreshLists` vendor request, and at each start for a
  binding marked `live` -- those two on Qt's thread pool (`refreshLists`), which reads the roll's
  settings again once the rows are in, fills the lists (`Document::fillLists`) and hands the result
  to `obs_source_update`. A source that cannot be read logs a warning and leaves its lists alone;
- `feed:name`, which is never read: rows arrive by the `SetList` vendor request, as delimited text,
  and go to every list bound to that feed through the list's own mapping -- in place of what it
  holds or appended to it. With no mapping the columns are an entry's cells in order.

New rows are data from outside, like a variable: `update` compares the new content against the old
with its variables and bound rows carried over (`takeBoundRows`), and when nothing else differs the
roll is laid out again under the frame and carries on rather than restarting.

The mapping sits in a panel beside the preview rather than in a strip above it: one row per
column, scrolling down as far as the file is wide, so a dozen-column spreadsheet needs no
sideways scrolling to reach its last column. Each row is labeled with the column's own name
from the header, which is also what the preview's header shows, falling back to `Column N`
when there is no header row or the name is blank. Toggling the header checkbox re-labels the
rows in place rather than rebuilding them, so a mapping the user has already set survives.

## Fonts

### Naming a face, not a weight

A family is a set of faces, and most of them cannot be reached by a weight and a slant. There is
no combination of bold and italic that means Condensed, and a family shipping Light, Regular,
Medium, Semibold and Black has five answers to "not bold" and no way to say which was meant. So a
style names a **face** as well as a family — `TextStyle::styleName`, the face's own name as the
family gives it — and `ui/FontPickerDialog` is where one is chosen: families on the left, that
family's faces beside them, effects and a sample underneath.

There is deliberately **no size in the picker**. A roll is laid out in video pixels and every
other measurement in the designer is a pixel spin box beside the thing it measures; a point-size
list inside a font dialog would be a second, differently-scaled answer to a question already
asked. The size row stays in the style editor with the rest of them.

`bold` and `italic` did not go away, and are written beside the face name rather than instead of
it. They are the **fallback**, and the reason they have to exist is that `QFont::setStyleName()`
switches off Qt's synthetic bold and slant: naming a face the machine does not have would drop a
roll designed in Semibold to the family's plain face rather than to the nearest weight it can
reach. So `makeFont()` asks `fontStyleAvailable()` first and only names the face when the answer
is yes, leaving the flags standing when it is not. They are also what a family shipping no bold
or no italic at all is drawn with — the picker offers those faces marked as synthesized, since
dropping them would take faux-bold away from every single-face family on the machine.

**A face is a file, not a family.** `DejaVuSans-Bold.ttf` holds the Bold and nothing else, so the
bundle records which faces each carried file declares (`BundledFont::styleNames`), read from the
file's own `name` table — ids 1/2 for the legacy pair and 16/17 for the typographic one, kept
apart so "Inter SemiBold" is never crossed with "SemiBold" to invent a face no font declares.
Three things fall out of knowing it:

- **The right file is carried.** `collectBundledFonts` reads the files supplying a face the roll
  actually names *first*, so a family too large to carry whole carries the faces the roll is set
  in rather than whichever files the directory walk reached before the cap.
- **A new face re-collects.** `refreshFontBundle` asks whether what is already carried supplies
  every face now used, not merely whether the family is carried. Setting one heading to a
  family's semibold changes nothing about the family and everything about which file has to
  travel.
- **A bundled file is registered for one face.** `installBundledFonts` used to skip any family the
  machine already had. It now skips only when every face the file declares is also already
  drawable — having Inter installed but not its semibold is an ordinary state, and there the
  bundled file is the only thing that can supply it.

The font window reports the same thing one level down: a family row carries a child row per face
the roll names, saying what will happen rather than only that something is absent, since a missing
face is the quiet failure — the family is there, the layout holds, and the roll goes out a weight
off. Faces are only listed where a style named one, so a roll that has never opened the picker
shows exactly what it always did.

A style written before any of this names no face, which is exactly what an empty `styleName`
means, so there is nothing to migrate. A bundle written before faces were recorded declares none,
which means *unknown* rather than *none*: such a file answers for its whole family, exactly as it
always has. The picker matches such a style by its flags and prefers a
real face over a synthesized one, so opening an old bold heading lands on the family's designed
Bold. A face the machine does not have is kept in the list, marked, and preselected: opening the
picker to see what a traveled roll is set in must not rewrite it on the way out.

### When the machine does not have the font

A style names a font by **family**, and a family name means nothing on a machine that does not
have that font. Qt substitutes something rather than failing, the roll still renders, and every
line comes out a different width from the one it was designed at — the failure mode a credit roll
can least afford, since a roll is a list of names and a name that has re-wrapped is a name that is
now in the wrong column.

Naming the missing family is not fixing it. So three things happen, in this order, and the order
is what makes each of them a fallback for the one before:

1. **The files the document carries are registered.** A roll bundles the font files behind the
   families it uses, inside the source's settings, so the scene collection is the one thing that
   has to be copied.
2. **A family still missing is rewritten to its stand-in**, if the document records one.
3. **Whatever is left is reported** — named under the designer's preview, logged once by the
   source.

`render/FontResolution.hpp` is all three, and `RollRenderer::layout()` and `measure()` go through
it rather than each caller doing so: a roll cannot be rendered in a font the document did not ask
for by somebody forgetting to resolve it first. The common case — every family present — copies
nothing and hands the document straight back.

### Carrying the files

`refreshFontBundle()` collects the file behind each family used and puts it in `bundledFonts`,
base64 inside `obs_data`. Four decisions are worth recording.

**The files are found by reading them, not by asking Qt.** Qt names every installed family and
never says where any of them lives. `util/FontFiles.hpp` walks the platform's font directories and
reads each file's own sfnt `name` table, because a file name is a guess — `DejaVuSans-Bold.ttf` is
a convention and a foundry that names its files by serial number defeats it entirely. The obvious
alternative, handing every candidate to `QFontDatabase::addApplicationFont()` to ask what it holds,
mutates a process-wide database the render thread is laying text out against, for every file in
every font directory on the machine. Parsing a few hundred bytes per file touches nothing.

**Every file declaring the family comes along**, not just the one Qt would pick for the style as
written. The regular, the bold and the italic of a family are separate files, and a roll that sets
one heading bold on the machine it was designed on needs the bold file on the machine it is
played back on.

**Collection happens on Apply, never on the render path.** Walking the machine's font directories
is a second's work the first time, and the render thread is the one place in this plugin that
cannot afford a second. Apply is also the moment the content is settled, so a font chosen two
keystrokes ago is in the bundle by the time the source is told anything. A family already carried
is not read again, so an ordinary Apply goes to the disk only for a family that has just appeared;
**Collect Now** in the font window is what reads them all again, for the case where the answer has
changed underneath — a font installed since.

**A file that cannot be found here never un-carries the one in hand.** This is the point at which
the feature could quietly undo itself: a roll opened on a machine that does not have its fonts,
edited, and applied would re-collect, find nothing, and throw away exactly the files it traveled
with. So a family the document already carries keeps what it carries whenever this machine offers
nothing for it. A family the roll has *stopped using* is dropped, which is a different question and
one this machine can answer.

**An installed family is never overridden by a bundled one.** Registering a second file under a
name Qt already knows leaves two families under one name and no way for a style to say which it
meant; the installed one is at least the font the user chose to install. Nothing is ever
*un*registered either — removing an application font invalidates font engines other threads may be
mid-layout with, and a few hundred kilobytes for the life of the process is not worth that.

Files are extracted to `obs_module_config_path("fonts")` and registered from there, named by
content hash: two rolls carrying the same font share one cached file, an updated font does not
overwrite the version an older collection was designed against, and a family name with a slash in
it cannot name a path outside the cache. With no cache directory set — the test harness, or any
caller with nowhere to write — the bytes go to Qt directly instead.

There are caps, because a scene collection is rewritten on every save and read back on every load,
so a bundle is paid for over and over rather than once: 8 MB per file, 32 MB per roll. Past them
the family keeps its name, reports as uncarried, and is left to a stand-in or an install. Loading a
bundle goes through the font store described under *Persistence*, because a document is loaded once
per frame of a slider drag.

Bundling is on by default and switchable off per roll, which is the setting that makes a
collection self-contained without anybody having to know fonts are a problem before they hit one.
The window says, permanently and next to the switch, that carrying a font file is redistributing
it and that most commercial licenses have something to say about that. It is not a dialog to be
clicked away, because nothing has gone wrong: the person choosing is the only one who can know
what their license says.

### Standing in for what cannot be carried

The other half is for the fonts that cannot travel — a license that forbids passing the file on, a
webfont that is not a file at all, a family this machine does not have either.
`fontSubstitutions` records a stand-in per family, and the renderer rewrites styles set in a
missing family to it.

**A stand-in is a fallback, not an override.** Which families are missing is a question only the
render layer can answer, so it asks and passes the answer into
`Document::applyFontSubstitutions()`; the model has no business knowing what is installed. What
falls out of doing it that way is the property that matters: install the real font and the roll
goes back to using it with nothing to undo. A machine that has the family never reaches the
stand-in at all.

Recording the choice is better than letting Qt make it even though the roll still is not in the
font it was designed in, because a recorded choice renders the same everywhere, including on the
machine it was made on. What goes to air is then what somebody approved rather than whatever each
machine's font matching happened to land on.

The rewrite reaches section styles and presets — a bound section is drawn from a preset — and
deliberately not `bridgeStyle`, since a bridge keeps its row's font and takes only ink from its own
style, so the family recorded there is never drawn with. `usedFontFamilies()` leaves it out for the
same reason: reporting it would send the user after a font nothing uses.

## Known limitations

1. **A bundled font is a whole font.** Nothing is subset to the glyphs the roll actually uses, so
   a CJK family costs its full size in every scene collection that carries it and may not fit
   under the per-file cap at all. Subsetting means rewriting the font's own tables, and a roll
   that renders every glyph but one is worse than one that reports the family as uncarried.
2. **Undo history lasts as long as OBS does.** A roll's undo and redo stacks are handed to the next
   designer window opened on it (`undoHistories`, keyed by source UUID) when that window finds the
   roll as the last one left it; they are not written to disk, and a window cancelled with changes
   unapplied leaves none.
3. **A nested marker's timing is piecewise.** `cueCrossing` walks the corners of a nested block's
   path; logos inside nested blocks still start by the roll's own position.
4. **An animated logo is bounded by what fits in memory.** Every frame is decoded up front at
   the drawn size, so artwork longer than 30 seconds (or 1800 frames, or 256 MB of frames)
   plays only its first part. This is a deliberate trade — see *Animated logos* — but it does
   mean a long clip is not a logo as far as this plugin is concerned.
5. **A logo is a picture, never a video.** GIF, APNG and animated WebP animate; WebM, MP4 and
   the rest are not decoded at all, on any platform or build, and are not recognized as
   anything either — a video in a logo slot is an unreadable file, logged as one and drawn as
   a placeholder. Converting a clip to an animated WebP is the answer, and the reason is in
   *Animated logos*: a linked libav is a plugin that stops loading the day OBS changes its
   FFmpeg, which is a far worse failure than not playing an MP4.
6. **Playback settings are per section in the designer, per logo in the document.** The model
   carries `LogoPlayback` on every `LogoRef`, and a hand-written or imported document with
   different settings per entry is honored; the editor writes one set of settings to every
   logo in a section, because a loop switch on each of twelve sponsor cells is a column of
   checkboxes nobody wants to fill in.
7. **Inline icons follow the line, not the effects path exactly.** An icon in text is inked as art
   (`paintInkedArt`), so its outline grows outward the way a logo's does rather than being stroked
   with the glyphs.
8. **A panel's outset is bounded by the roll.** A panel paints outside its own box, but the strip is
   exactly as tall as the layout made it — so an outset on the very first or very last section has
   nothing outside the roll to be drawn into and is cut there. The lead-in, the lead-out and a
   Spacer are the room; nothing here can be reached past them, because giving a panel the power to
   grow the strip is exactly the power to change the roll's duration that the feature is built not
   to have.
9. **A panel's image is a still.** An animated file in a panel contributes its first frame. The
   strip is rasterized once and scrolled, and unlike a logo a panel has no quad of its own to be
   drawn over the top of it — the hole-and-overlay trick has nothing to hang a background on.
10. **A roll stops at 200,000 pixels.** `kMaxStripHeight` is a guard against a runaway import, and it
   is about 37 minutes at the default speed -- but a roll that reaches it is cut off there, and what
   is past the cut is not drawn. The layout is marked `truncated`, the designer raises it as an
   issue, and the log says so; nothing splits the roll for you.
11. **A library rename is followed but never forced.** A document that already has a preset of
   its own under the new name keeps its link under the old one — merging two presets is not a
   rename — and migrates by itself if the clash is ever resolved. The manager says so when it
   happens.

### Addressed since the first cut

- Five structural changes with no change to what a saved roll draws (the harness's pictures are
  byte-identical across them): layout produces a tree that painting, culling and the designer's
  boxes all read (*Render pipeline*); a section is a shape rather than one of thirty type names, and
  the renderer has one heading path and one list grid (*Data model*); plain fields are described
  once in a schema that persistence and the editor's rows both run off; markup is parsed into text
  runs instead of marker characters (*Variables, markup and conditions*); and the designer's section
  list is a `QAbstractItemModel` over the document (*Designer window*).

- Containers (`Group`, `Row`), `Table`, nested sticky blocks, variables and inline markup, the
  built-in icon pack, typography options (letter spacing, case, shrink to fit), list options (sort,
  dedupe, balanced columns, conditions, lists bound to a file, a link or a websocket feed), fitting to a media source's
  length, and a list of further ending actions (`Document::endingActions`, edited from the Roll
  menu and run from `advance` by their own delays). Undo now outlives the window.

- Three playback features, all of them playback settings rather than content -- `contentOnly` blanks
  them, so changing one lays nothing out again and the source rebuilds only its timeline.
  *Fit to a length* bisects the scroll speed against the timeline itself (a faster roll is never
  longer, which is all bisection needs, and holds and fades are fixed time a formula would get wrong);
  played as pages it solves for the hold instead. *Edge fade* is a per-draw flag on the draw list and
  a per-pixel ramp: the GPU shader computes it from each pixel's canvas row, and the designer paints
  fading runs into a buffer and masks it with the same `edgeFadeAt`; a sticky card fades only while
  it moves with the roll (`BlockFrame::held`). *Pages* are cut by the timeline from the layout's
  section extents (`RollLayout::spans`) and Page Break markers, so the layout and every picture are
  shared with the scrolling roll; the timeline schedules each page's entrance, hold and exit and
  `composeFrame` draws each page's own layers at the page's position and opacity. The live harness
  checks the GPU against the designer for both, row by row for the fade.

- Five more kinds of section: a stacked list (up to four lines per entry, in four styles), image
  cards (a picture over a title/subtitle pair, with a row of pictures sharing a band so captions
  line up), an icon list (a picture sized to the capitals of its line), a paragraph (blank-line
  paragraphs, optionally justified) and a QR code (encoded by the vendored `qrcodegen`, drawn as
  whole-pixel squares on a plate with a quiet zone). The three lists come in one-column and
  multi-column forms and share one grid in the renderer, so a list in one column is a grid of one
  column; they are offered as further answers to the list editor's "each entry is" question
  rather than as new base types. A stack spends the bridged row's two subtitle styles on its third
  and fourth lines, so the entry's four texts and the section's four styles stay paired the same
  way in every type. A code's text is cut to the byte-mode capacity of a version 40 symbol before
  it is encoded, which is what guarantees the encoder never refuses it -- the code is always drawn.
- A QR code can be styled (`QrDesign`): module shapes, separately shaped and colored eyes, a
  gradient mapped over the whole code, rounded plate corners and a centre logo that clears the
  squares behind it and forces High error correction. The eyes are drawn apart from the data
  squares, as a frame and a pupil each, and every part is concentric along the lines through an
  eye's middle -- where a reader looks for the 1:1:3:1:1 run -- so a round eye reads as the square
  it replaces. None of it changes the code's size or position. Shapes that ZXing or WeChat failed
  to decode in a sweep of every shape, module size and logo combination (leaf eyes, diamond eye
  frames) are not offered; a diamond frame in a document is drawn square.

- The renderer was rebuilt around a picture per section rather than one picture of the whole roll
  (see `docs/design/layered-renderer.md`). Editing one section redraws one section; a long roll holds
  only the part of itself near the frame, on the GPU and in memory; a rebuild keeps every picture it
  did not change; and the designer rasterizes at its own scale and only what it shows. On a
  2,000-name roll, showing an edit went from about five seconds of rasterizing to a few milliseconds.
- Playback is a timeline: where everything is, as a pure function of roll time, tested directly. Two
  cards that wait for the roll now come up one after the other rather than together, a parked roll
  shows the same frame however it was dragged there, and the designer shows how long the roll really
  runs, holds included.
- A logo inside a sticky block animates, drawn over the block wherever the block goes.
- The source composites premultiplied pictures in linear light and is sRGB-aware, which removed a
  dark fringe that moved with the roll and thinner edges wherever the source was filtered or nested.
- An update -- once per frame of a slider drag, on OBS's compositing thread -- went from about 180 ms
  to about 11 ms on a long roll carrying fonts: fonts are stored by hash and decoded once, and a
  change is found by comparison rather than by serializing the document twice.
- An obs-websocket vendor drives a roll from outside OBS.
- Clicking a section in the designer's preview selects it.

- Backgrounds: a panel — a color, a gradient or an image, with rounded corners and a border —
  behind a section and behind each of the things it draws, bindable to named presets that publish
  into the machine-wide library alongside the text styles. It never takes part in layout, so a roll
  can be given cards and bands after it has been timed.
- A Sticky Ending Block: a section holding sections of its own that pins itself to a place on the
  canvas while the rest of the roll scrolls past behind it, holds, and then either stays put and
  ends the roll or carries on up and off. It can also wait for the roll to leave the frame entirely
  and fade up into the empty screen behind it, and can leave without ending anything, so that one
  card follows another.
- A bridge can be nothing at all — two columns of text held apart by a plain gap — and a bridged
  row can carry a subtitle under each of its two sides, each in a style of its own.
- Section dividers are rebuilt around lanes of lines and pieces. A divider is one or more lanes,
  each its own line with its own rule, thickness, inset and parts, so three lines can be three
  different lines; a piece can break every lane at once. Within a lane, lines share the room by
  weight, so where a piece sits is just the lines either side of it, and any number of pieces can
  sit anywhere along a rule. Dividers are symmetric by default — the left half is designed and the
  right is its reflection — and can be laid out freely when not. Any part can be drawn in a color
  of its own, nudged off the line, flipped, turned, given a minimum length, or marked to be dropped
  when there is no room; the divider itself has a length and a placement. Older dividers are
  brought into lanes on load and draw as they did.
- A divider can draw itself on as it scrolls into frame — from the center, the left or the right —
  placed by where it is on the frame, so it looks the same at any speed and when scrubbed. The
  editor's preview plays it.
- Dividers can be saved to the machine-wide library and picked again in any roll on the machine;
  saved ones are renamed and deleted from the same menu.
- The divider editor is built around dragging. A live preview drawn by the real renderer sits over
  a palette of every line, shape, word and image; parts are dragged onto a lane, dragged to reorder,
  dragged back onto the palette to remove, and a line's edge is dragged to give it more of the
  room. The reflected half of a symmetric lane is shown faded past a mirror line. Lanes are tabs,
  and whatever is selected is edited beside them. Twenty finished designs start it off.
- The section editor's style groups fold away like the rows above them, and a group can now be both
  switched off and folded — the checkbox and the disclosure triangle side by side, saying different
  things.
- The section editor asks for a base type and a few switches rather than one of thirty-odd types, and
  its rows are gathered into groups that fold away, every one of them opening folded.
- Adding or duplicating a section asks what it is called, so a roll of forty reads as a list of
  names rather than of types. The name is optional and the field stays in the editor for changing
  it later.
- Deleting a section asks first.

- Animated logos: GIF, APNG and animated WebP through Qt, drawn as their own quads over a hole
  the strip leaves for them, with per-logo loop, start-on-entry, speed and
  shadow-follows-animation settings.
- A machine-wide style library, with a document's presets linking to it, a copy kept as the
  fallback, a manager for publishing and linking, and live reload when it changes underneath a
  roll.
- Renaming a library preset takes the rolls bound to it along: the library records the rename and
  every document rewrites its own preset and bindings the next time it is brought up to date,
  including a scene collection that was not open when it happened.
- Rasterization moved off the UI thread onto a shared render thread, for both the source and
  the designer preview.
- Drag-and-drop reordering in the section list.
- `HideSelf` now walks every scene rather than only the current one.
- Per-document style presets, with editing a bound style editing the preset.
- Undo/redo in the designer, over sections and presets.
- Missing fonts are surfaced in the designer and the log instead of silently substituted.
- A missing font is now resolved rather than only reported: the roll carries its own font files
  inside the scene collection, and names a stand-in for the ones it cannot carry.
- Gradient fills, outlines and drop shadows on any style, preset or not.
- Bridges drawn from SVG art rather than from a string of characters, from a table of types
  that takes a new one without the renderer or the editor changing.
- A section box — a width and a placement — so a section can sit against one edge of the canvas
  with its margin still holding it clear of that edge.
- Logos cast the style's drop shadow, the same as text and bridge artwork.
- Two more ways into the designer — the Tools menu and a per-source hotkey — so it is no longer
  reached only through the properties window.
- The preview's canvas frame means something again: the canvas is inset from the pane's edges and
  the roll below one screenful is dimmed.
- Color buttons paint their swatch instead of carrying a stylesheet that leaked into the color
  dialog they opened.
- A layout overlay in the designer, drawing every section box, content area, text block, logo and
  bridge the layout placed.
- A logo row that moves with its text is placed by the section's own placement, so the setting
  named after placing a section can move one.
- The roll advances by the video's frame interval rather than by a jittering wall-clock delta,
  which is what made it appear to catch every few seconds.
- The preview scrolls until the end of the roll reaches the canvas frame rather than the bottom
  of the pane.
- Gradient stop rows are sized from the value they hold rather than from the button beside it.
- Title/subtitle lists, in one column and over several, for the run of pairs — a position over
  the name that holds it — that the bridged row was the only way to set.
- A bridge can be inked separately from the text either side of it — color, gradient, outline and
  shadow — without any of the row's geometry moving for it.
- A manual scroll mode on the source, parking the roll at a position on a slider instead of
  playing it, so a section in the middle of a long roll can be looked at while it is being written.
- Rebuilds are queued only when the document's *content* changes, rather than on every settings
  edit, so a slider drag no longer re-rasterizes the whole strip once a frame.
- A Section Divider type: an ornamental rule composed from an end cap, a rule and a list of
  centerpieces, drawn from a shape library that takes a new shape without the renderer, the
  editor or the persistence format changing.
- Title and Header types that carry a subtitle of their own, with and without a logo, so the
  stacked pair the lists have always offered can be set as a single heading.
- A committed offscreen test harness, so a graphical change is checked and looked at without
  building one from scratch first.

## Verifying changes

Two harnesses. The offscreen one (below) answers everything about layout, rasterizing, the timeline
and persistence in a few seconds. The **live** one, `tests/live`, loads the built plugin into a real
libobs on a real graphics device and plays rolls -- speed, linear-light output, edits mid-roll, the
finish, a fast 300-section roll with no empty frame, scrub jumps, the designer's preview -- and is
what checks the shader, the GPU residency and the source's playback, none of which the offscreen
harness touches. See `tests/README.md` for running it.

The plugin builds clean against libobs and Qt 6 with `-Wextra -Werror`.

### The test harness

`tests/` is a CTest target built by `-DENABLE_TESTS=ON`, off by default so a plain plugin build
is unchanged. It compiles `model/`, `render/` and `util/` directly rather than linking the plugin
module: none of them carry `Q_OBJECT` or touch Qt Widgets, so the harness needs no moc, no UI and
no running OBS, and the whole run is a few seconds while a single `--filter`ed suite is tens of
milliseconds — fast enough to sit in a loop with while a layout is being worked out. See
`tests/README.md`.

Three things about its shape are deliberate, and each of them was arrived at by getting it wrong:

**Boxes and ink are different questions.** The layout boxes say where the layout *put* something;
the ink says where pixels landed. A centered title in a wide column inks the middle of it, so a
check meaning "the leader reaches the words" has to ask about ink while one meaning "the column
is the full width" has to ask about boxes. Asking the wrong one is the main way a check passes
while the thing it names is broken, and `Probe.hpp` offers both under names that say which.

**No golden images.** Text rasterizes differently across font versions, hinting settings and
platforms, so a committed PNG would fail on machines where nothing is wrong. `--artifacts` writes
the scenes out to look at; everything that must hold is a measurement, and measurements are
written as relations between two renders rather than as absolute pixel counts wherever they can
be — `this pair is as tall as that single line` survives a font update, `this pair is 84 px` does
not.

**Every check is broken on purpose before it is trusted.** A check that has never failed may be
asserting nothing. Writing the break first is also what catches a check that is *too strong*: the
first version of the bridged-leader check asserted that adding a subtitle never moves the leader,
which is only true when the text block is taller than the logo beside it — with a taller logo the
block is centered and the leader rises with it. The invariant that actually holds everywhere is
that the leader hangs a fixed distance below the top line of the block, and that is what is
asserted now, with the two regimes checked separately underneath it.

Renderer and parser changes before the harness existed were validated with the same approach in
an ad-hoc form, covering the `obs_data` round trip for every section type, measure/render
agreement, tile contiguity and the tile-height cap, alpha format, hidden-section handling,
and the CSV parser's quoting/line-ending/delimiter-detection cases.

Bridge artwork was validated offscreen as well: every built-in type across all three fill
modes, checking that tiles stay inside the gap they were given, never overlap, and — for a
spreading type under `Stretch` and a scaling type under either filling mode — meet both ends of
it; measure/render agreement over a document holding every type; the `obs_data` round trip for
the new fields; a document written before the art types existed still loading as a text bridge
with its string intact and a thickness to fall back on; a custom tile sized from its own
viewBox, and a custom bridge with no file or a missing one drawing nothing rather than failing
the strip; a leader picking up the same gradient, outline and shadow as the text either side of
it; and a logo row bridged across to its text taking the same art on the same baseline.

Fills were validated the same way: each of solid, linear, radial, outline, hard and soft
shadow and all three together rendered offscreen and inspected; the `obs_data` round trip for
the new fields; a document written before fills existed still loading as plain solid text
with no effects and no bleed; a bridged row's leader picking up the same sweep and the same
outline as the text either side of it; and a 30 px blur straddling the 2048 px tile seam,
where the summed alpha of the rows either side of the boundary has to stay continuous rather
than dropping to zero on one side.

Section dividers were validated offscreen the same way. The model: every field of every element of
two lanes through the `obs_data` round trip and the designer's JSON export, compared whole; stored
zeroes told apart from missing keys; a hand-written file with fifty lanes, negative thicknesses and
an unbounded join clamped to something drawable; an empty lane list loading as one empty lane. The
migration: an absent divider becoming one plain line; single old cap shapes becoming the first and
last parts of a non-symmetric row, the far one flipped; a whole old divider — mirrored arrows, a
dot-diamond-dot middle, three tapering rules — becoming a symmetric three-lane divider whose middle
lane is the half-row with the diamond on the axis and whose outer lanes are inset rules broken by
its ornaments; the old default divider recognized as the Arrow Rule design and drawing symmetric;
and an old middle slid to one end becoming a row the word leads.

The layout, by its ink: a symmetric divider inking the same columns at both ends, and the same list
not reflected being lopsided; a center piece drawn once on the axis and a pair either side of it;
a word drawn the right way round at both ends of a symmetric divider and counted towards the roll's
fonts; a lone line reaching both edges and pieces that measure to nothing leaving no hole; space
holding room open while drawing nothing; equal weights centering a piece, one to three putting it a
quarter of the way along, and a piece written first or last leading or closing the rule without the
height moving; an optional flourish dropped when a lane's minimum lengths do not fit; a joined line
leaving no empty columns where a held-apart one does, at the same width and height, and a join
dragged to its far end staying inside the box; three lanes drawing three separate bands of their own
thicknesses, inset lanes starting further in, and a piece in one lane not moving another; a
spanning piece cutting the other lanes around itself; a piece and a word in colors of their own
drawn in them while the rule keeps the divider's ink; turned and offset pieces growing the divider
to hold them; a divider of half the width placed left, centered and right; every shape as a piece
and every line drawn inside its box; and every design picked onto a divider set up as something
else, keeping the section's own length, alignment, tint, padding and style, drawing inside its box,
and reloading as the same design.

The draw-on was checked through the compositor itself: nothing of a revealing divider drawn below its
start line; halfway through its length, half of it drawn and centered on its own middle when it
grows from the center, or starting at its left edge when drawn from the left; the whole picture
uncut once complete; every divider whole in a view that is not the canvas; a divider with no reveal
drawn whole as soon as it is on the canvas; a reveal leaving the picture's key unchanged; and the
reveal saved and loaded. Saved dividers were checked through the library file: every field of a
two-lane, two-color, non-symmetric, revealing divider read back exactly beside the styles; a save
under a taken name replacing it; an empty name refused; a rename onto a taken name doing nothing;
renames and removals reaching the file; and a hand-edited file's unnamed and duplicate entries
dropped.

The editor was driven offscreen as well: a part dropped onto the track through a real drag-enter,
drag-move and drop landing where it was dropped; moving it, clicking a palette tile to add after the
selection, and dropping chips back on the palette to remove them; the design picker falling back to
"your own design" on an edit and naming the design again when the edit was undone; a line's edge
dragged to a new weight; a color, a new lane and a lane's own thickness set from the inspector;
symmetry switched off; a round trip through the section editor keeping the divider and the
selected lane; Delete removing the selected part; a saved divider appearing in the picker and naming
the divider it matches, and being picked back after a built-in design; and a reveal surviving a
design pick.

Row geometry and the section box were checked the same way, against the previous build as well
as the new one so that each case is known to fail before it passes: every bridged row staying on
one line across both sizing modes and both filling modes, including a left text that overruns its
tab stop with the rest of the row free; both sides of a row keeping a shared baseline when one of
them carries a character the family cannot supply and the line is really laid out against a
fallback engine's ascent; a half-width section placed left, right and centered keeping its ink
inside the box it was given while a full-width one still spans margin to margin; measure/render
agreement over a document holding every section type; the `obs_data` round trip for the two new
fields and a document written before them loading full width and centered; and a logo's shadow
landing at its offset without changing the strip's height.

The layout overlay, the logo row's placement and the two designer sizing fixes were checked
offscreen against the previous build as well as the new one, so each case is known to fail before
it passes: a Hug logo row landing hard left, centered and hard right as the section placement says,
at full width as well as half; every combination of placement, logo side, alignment, margin and
overlong text keeping its ink inside the section box it was given; one section box and one content
box per visible section, contiguous from the lead-in to the strip's end, with every text, logo and
bridge box inside its own section's content area, nothing reported for a hidden section, and a
render that asks for no boxes coming out identical to one that does; the end of the roll reaching
the canvas frame at full scroll for a strip longer than the pane and for one shorter than it,
where the pane previously would not scroll at all; and a stop row staying the height of its
position spin box under a theme whose buttons are taller than one, with the swatch filling that
row and neither scroll bar appearing.

Title/subtitle lists were checked the same way, each case against the previous build as well as
the new one so that it is known to fail before it passes: the two lines of an entry separated by
`subtitleGap` exactly and consecutive entries by `entryGap`, over a list whose two styles are set
at different sizes; every line staying inside the content area it was given; `subtitleFirst`
swapping both which style is drawn on top and which *text* is — checked separately, since a list
whose styles swap without its texts measures identically to one where both do, and only a title
wrapped to two lines against a single-line subtitle at the same size tells them apart — while
leaving the section's height unchanged; an entry with no subtitle measuring exactly as tall as
the same text in a plain `TextList`, and one with no title drawing a single line; a title set
left against a subtitle set right inking opposite halves of the column, read off the rendered
pixels because the layout boxes report the column rather than the ink; a multi-list filling
across and filling down putting the same entries in demonstrably different columns, with each row
clearing the tallest pair above it; the `obs_data` round trip for both new fields across every
section type; a document written before either existed loading title-first with the default gap,
and a stored gap of zero surviving as zero rather than being read back as that default; and
measure/render agreement plus tile contiguity over a document holding all nineteen types.

The subtitle headings were validated offscreen the same way, each case against a deliberately
broken build as well as the working one so that it is known to fail before it passes — a logo
centered on the title line rather than on the block, a leader pinned to the title's baseline
whatever the stacking order says, a `Section::save` that drops the new field, and a `Hug` group
measured from the title alone. Over 311 checks: every section type's id round-tripping and
staying unique, with the four new ids checked by name since a scene collection carries them; the
`obs_data` round trip for `secondaryText` across every type and through the designer's JSON
export, a section written before the type existed loading without a subtitle, and a stored
`subtitleGap` of zero surviving as zero; the defaults, including the logo variants inheriting the
`Hug` placement and the drawn bridge every logo type is handed, and the plain `Title` keeping the
defaults it had; a heading with its subtitle blank measuring *exactly* as tall as a plain
`Title`; the two lines separated by `subtitleGap` and by nothing else, both laid out into the
full content column, with flipping the stack swapping which line is on top and leaving the height
alone; nothing drawn into either padding; the logo row's block centered against the logo rather
than the title line, `logoGap` holding exactly, the hugged column widening for a subtitle wider
than the title with both lines sharing it, and a short logo leaving the pair deciding the row's
height; a `Bridged` logo row's leader staying put when a subtitle is added under it and moving
when the stack is flipped, and an empty heading still placing a leader rather than failing; and
measure/render agreement, tile contiguity and every reported box staying inside its own section's
box over a document holding all nineteen types at once.

Two of those checks are there because a report of a subtitle "running off the edge" turned out to
be neither. Nothing was clipped — the ink stopped two pixels short — and a plain `Header` set in
the same string, size and alignment inked the same final column, so what was being seen was
right-aligned text in a box whose edge is the canvas edge, which is true of every section type in
the plugin and of `marginX` being zero. A **containment sweep** now pins that down: 5,832
configurations of a logo row — three types across placement × side × alignment × gap × section
width × margin × nine title/subtitle pairs — with no box the layout places leaving its content
area, and it catches a `Bridged` column that stops being clamped to the space the logo leaves.
What the report *did* turn up is the gap above: measured, a bridged pair's leader reached the
title at 86 px against the 28 px a single line gets, purely because the title was centered in a
column its subtitle had sized. That is now pinned from both ends — a pair pointed at its leader
closing the gap to exactly what a single line closes it to, and the alignment demonstrably being
the knob that moves it, so a placement that silently overrode alignment could not pass by
looking like the fix.

The designer's layout was checked offscreen too, by giving the editor more height than it needs
and measuring the largest run of empty space between its visible controls — 6 px for every
section type with the trailing spacer, against 22 px for a Title and 123 px for a Logo Title
without it — along with the entry table holding its minimum height and the section box surviving
a round trip through the editor's widgets.

The bridge's own ink and the manual scroll mode were checked offscreen the same way, each case
against a deliberately broken build as well as the working one so that it is known to fail before
it passes — a merge that replaces the whole style, a renderer still passing the section's style to
`paintBridge`, a `renderKey` that does not blank the scrub fields, and a `video_tick` that falls
through to playback anyway.

For the ink: that switching `useBridgeStyle` on changes **no** measurement anywhere — `measure()`,
every layout box and the strip's own tiling all identical — against a bridge style deliberately
unlike the row's in family, size, weight, alignment, line spacing, fill, gradient, outline and
shadow at once, over the whole bridge type × fill × sizing × one-sided matrix and for a `Bridged`
logo row, since that invariant is the entire justification for merging only the ink; that the
leader really is recolored, read off the rendered pixels, while the pixels of the text either side
of it come out byte-identical, for a text bridge as well as for dots and diamonds; that
`effectiveBridgeStyle` takes each ink field from the override and each layout field from the row;
that a preset bound to the bridge contributes its color and not its font size, and that deleting
that preset unbinds the bridge rather than leaving it dangling; that the bridge style's own bleed
is the one `effectBleed` reports when it is the heaviest, with a fixture long enough to be tiled
keeping ink either side of the seam; and the `obs_data` round trip for all three new fields, with a
section written before they existed loading with the override off and its bridge style seeded from
the section's own.

For manual scrolling: that the rebuild gate (then a JSON key, now `Document::sameContent`) is
unchanged by every one of the playback fields and changed by every content one, which is the
property the whole rebuild gate rests on; that the
parked offset is the right share of the travel at each end and the middle, clamps outside 0–100,
and re-resolves against a strip that has since been rebuilt taller; and that a hundred and twenty
ticks in manual mode leave the offset, the phase and the pending action exactly as they were, with
a control fixture that advances under the same ticks.

Font resolution is checked the same way, and against the same deliberately broken builds: a
`applyFontSubstitutions` that returns without doing anything, an extraction that never writes the
cache, and a `name` table reader that indexes the full name instead of the family. What is pinned
is that `usedFontFamilies()` reports what is really drawn — hidden sections and logo headings
contributing nothing, a divider only when its center stack holds text, a bound section's preset
rather than its own style, and never a bridge style; that a bundle and its stand-ins survive the
`obs_data` round trip byte for byte, that a document written before any of it existed loads
carrying fonts by default, and that an unreadable bundle entry is dropped rather than taken; that
the family read out of an installed file is a name **Qt** knows that font by, which is what stops
the reader from agreeing only with itself and indexing every file under a name no lookup asks for;
that a family is found in a file whose name says nothing about it; that registration extracts once,
shares one cached file between two rolls carrying the same font, skips a family the machine already
has, and registers nothing at all from bytes that are not a font.

The substitution check is written as a relation rather than as pixel counts, since what a stand-in
means is "render as though the style had named this family": a roll with the stand-in inks exactly
as wide and as tall as the same roll naming that family outright, and measures to the same height.
It is also made able to fail — the stand-in is chosen from the families whose metrics differ from
what an unknown family falls back to, because one that measured the same would make "the
substitution was applied" and "nothing happened" the same picture.

What is still unverified: the designer's own wiring, since nothing here drives Qt Widgets, and
`update()`'s re-arm and park paths, which want a live `obs_source_t` rather than a document.

Two pieces can already be tested without libobs at all, which is the shape the rest of the
harness should take:

- `RenderThread` needs only Qt Core — post ordering, posting from several threads at once, a
  job posting its own follow-up, and jobs posted after `stopRenderThread()` being dropped.
- Row placement needs only Qt Gui, for real font metrics. Worth covering because the geometry
  is where these section types' behavior lives: that the Bridged defaults still reproduce
  the old 50/50 layout, that the tab stop holds across rows of different lengths, that both
  edges are met whenever the mode says they should be, that overlong rows shrink in
  proportion, that a filled bridge covers the gap it was given, and — across the whole
  fill × sizing × one-sided matrix — that only `Natural` + `Fixed` leaves a row short of the
  full width. For logo rows: that `Hug` holds `logoGap` exactly across every alignment and
  side while `Edge` demonstrably does not, and that a `Bridged` logo row caps both ends with
  the leader padded off each.

Most of that has since been promoted into the CTest target described above; what remains outside
it is the designer's own wiring, since nothing there drives Qt Widgets.
