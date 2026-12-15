# UI design: Project Dodo's screen

Every menu Project Dodo draws follows one design: the launcher's main menu and setup pages, the in-game settings screen
(F1), their popups and overlays. A new menu, page, popup or control uses the parts below as they are, with the values
given here, so it looks and behaves like the screens already there. When something new is truly needed, it is built
from these parts and added to this document.

The look comes from the Project Dodo emblem (`tools/make_emblem.py`): a cream dodo on a dark green tile with a coral
beak. A screen is one card: a dodo-green header band with the emblem, the name and the page tabs, a cream page of
rows in one column, and a footer with key guides and the lit row's explanation. The structure (rows lit by a focus
bar, values stepped with left / right, switches, key guides, tabs changed with the shoulder buttons) follows the
Horizons fork's launcher and F1 redesign (ProjectHorizons/Horizons 6799542 by Rafa, MIT); the shapes, colours and
icons are Project Dodo's own, drawn in code.

## Principles

1. **Ink is deep green, never black.** Text and line icons on the page are `kThemeInk` or `kThemeInkSoft`; cream on
   dodo green.
2. **Every colour means something.** Dodo green: the header, the open tab, key guides, a switch that is on. Coral: the
   one action that matters on the screen (Play, Next, Start, Resume) and the lit row. Leaf green: done. Lagoon teal:
   progress and keyboard focus edges. Bell orange: warnings. Brick red: errors, quitting, deleting.
3. **One coral action per screen.** Everything else is quiet paper or dodo green.
4. **One list per page.** A settings page is rows in one centred column; Home alone puts its island panel beside its
   list.
5. **Everything clickable answers.** The pointing hand on hover, the focus bar under the lit row, a key guide that
   brightens under the pointer.
6. **The footer says what the keys do.** Key guides name the player's own keys (keyboard, Xbox, PlayStation or
   Nintendo) and are clickable too.
7. **Same sizes everywhere.** Sizes are design pixels for a 1280x720 window times the screen's scale, so a screen reads
   the same on a laptop, a 4K monitor or a phone.

## Colour

Defined once in `runtime/src/ui/theme.h` (`kTheme*`). Use the names, not new values.

| Token | RGB | Hex | Use |
|---|---|---|---|
| `kThemeHeader` (dodo green) | 20, 69, 61 | `#14453D` | The header band, the open tab, key guides, a switch that is on, quiet dark buttons |
| `kThemeHeaderSoft` | 43, 99, 88 | `#2B6358` | Shoulder-key caps, a hovered key guide |
| `kThemeCream` | 255, 243, 220 | `#FFF3DC` | Text and icons on dodo green, the open tab, switch knobs |
| `kThemeAccent` (coral) | 255, 122, 92 | `#FF7A5C` | The one action (`kThemeSun` is the same), the focus bar's tab, section rules, the header's edge |
| `kThemeAccentPale` | 255, 225, 212 | `#FFE1D4` | The focus bar, a hovered tab in F1's page list |
| `kThemeSunDeep` | 214, 88, 60 | `#D6583C` | The coral button's lip |
| `kThemeInk` | 29, 59, 53 | `#1D3B35` | Text on the page |
| `kThemeInkSoft` | 92, 122, 114 | `#5C7A72` | Descriptions, notes, the footer's explanation |
| `kThemeSand` | 255, 243, 220 | `#FFF3DC` | The page |
| `kThemeSandDeep` | 234, 219, 190 | `#EADBBE` | Edges, the footer's line, the thin part of a rule |
| `kThemeBoard` (paper) | 255, 250, 239 | `#FFFAEF` | Panels, popups, fields, quiet buttons, chips |
| `kThemeLeaf`, `kThemeLeafDeep`, `kThemeLeafPale` | 120, 195, 106 / 62, 140, 80 / 227, 243, 220 | | Done, enabled, chosen tiles |
| `kThemeLagoon`, `kThemeLagoonDeep` | 78, 182, 165 / 31, 122, 106 | | Progress, keyboard and controller focus edges |
| `kThemeBell` | 240, 164, 58 | `#F0A43A` | Warnings, "applies after a restart" (darkened to 78 %) |
| `kThemeCoral` (brick) | 206, 72, 64 | `#CE4840` | Errors, Quit, Delete |
| `kThemeDim` | 196, 200, 186 | `#C4C8BA` | A switch that is off |

Derived colours, never new ones:

- **A lip** is its face darkened: `theme_shade(face, 0.8)` (coral and quiet faces use `kThemeSunDeep` / `kThemeSandDeep`).
- **A hovered face** is brightened: `theme_shade(face, 1.15)`.
- **A tinted badge** (a page's or action's colour): fill `theme_shade(c, 1.62)`, icon `theme_shade(c, 0.62)`.
- **Ink on a face**: `theme_ink_on(face)`: deep green on light faces, paper on dark ones.
- **Behind the in-game screen**, the game is dimmed with `rgb(10, 36, 32, 140)`; behind popups, dodo green at 45 %.

Category colours (badges only): video `rgb(92, 172, 222)`, controls `rgb(166, 138, 214)`, amiibo `rgb(246, 190, 80)`,
Discord `rgb(110, 122, 240)`, about `rgb(176, 140, 100)`; the others use the tokens above. In the launcher a button
asked for in blue (`kBlue`: Import, Open save) is dodo green.

## Type

| Role | Font | Size (design px) |
|---|---|---|
| Titles, headings, big buttons, row titles, step numbers | Fredoka SemiBold (600) | 30; headings ×0.78, row titles ×0.72, popup titles ×0.8 |
| Text, buttons, fields | Nunito Bold (700) | 20 |
| Descriptions, hints, chips | Nunito Bold (700) | 20 × 0.82 to 0.87 |

Both fonts are compiled in (`assets/fonts/`, SIL OFL). Nunito draws what Fredoka lacks (Cyrillic), and the system's
fonts are merged under both for what is left and for CJK; a player's own `fonts/ui.ttf` replaces the text font in the
game. Text is left-aligned in rows and centred in buttons, chips and the hero panel. Every string is an i18n key (`runtime/src/ui/i18n*.inc`), never literal text, except
proper names.

## Icons

Lucide (ISC), outline style, drawn from the icon font through `theme_icon(dl, icon, centre, r, colour)`; the glyph is
`r × 1.7` px. Only the glyphs the menus use are compiled in (`assets/fonts/Lucide-launcher.ttf`); their codepoints are
named by IconFontCppHeaders' `runtime/src/ui/IconsLucide.h`.

- **Play is always the filled triangle**, never Lucide's outline (row arrows, the Play button).
- Icons sit on a tinted badge (icon in the deep tint), a solid disc (white icon) or plain paper (ink icon).
- One icon per meaning: settings `settings`, online `globe`, saves `house`, add-ons `package`, mods `puzzle`,
  folder `folder-open`, rebuild `hammer`, desktop shortcut `monitor-down`, prepare again `refresh-cw`, credits `heart`,
  download `download`, warning `triangle-alert`, info `info`.
- **Adding a glyph**: add its codepoint to the subset and regenerate `Lucide-launcher.ttf` from lucide-static's
  `lucide.ttf` (the version `IconsLucide.h` was generated for) with fontTools, removing the `GSUB`, `GPOS` and `GDEF`
  tables first (their ligatures break the subsetter); then map it in `theme_icon`.

## Surfaces

**The card.** The launcher's card is its whole window; F1's is a rounded window (at most 1180 × 680, centred) over the
dimmed game, with a soft drop 6 px under it.

**Header band** (`theme_header`): dodo green, 84 px tall in the launcher (72 in portrait), with a faint cream line and
a 3 px coral edge along its bottom. At the left the brand (`theme_brand`): the emblem 48 px, "Project Dodo" in Fredoka
cream and "New Horizons Recomp" under it where it fits (then the name alone, then the emblem alone). At the right the
page tabs or the setup's steps (`theme_tabs`). A newer release shows between them as a cream pill with its button
where it fits, else on Home. F1's band holds the brand, the open page's name in a cream pill and Resume (coral).

**Page.** Cream. The rows in one column at most 853 px wide, centred, at least 80 px from the window's sides (24 in
portrait); Home, its island panel and its list side by side, takes the whole width. A page that overflows by under
12 px grows into the space over the footer instead of scrolling.

**Panel.** Paper on the page, rounding 22 to 24, a 1.5 px `kThemeSandDeep` edge (Home's island, F1's page, cards).

**Section heading** (`theme_rule`): the heading in Fredoka ×0.78 ink, then a rule: a 36 px coral stroke 2 px thick and
a thin sand line to the column's end. Never dashes.

**Footer.** A 1.5 px sand line across the window; key guides (`theme_key_guide`) from the right, 6 px apart: what A
does (the word after "A" in `nav.hint`), Back (B) where it leads somewhere, Quit (the controller's minus: −, View or
Share; no key on the keyboard). At the left the lit row's explanation in soft ink, else a notice in leaf green; two
lines fit, a longer one gets smaller (to 0.8 of the body) and past that goes above the footer over the whole width.
On a phone without a controller, no A guide. F1's footer keeps the restart note and Restart now (Android), and its key
guides name B, A and the shoulder keys before Quit game.

## Controls

**Button** (`theme_button(label, size, face)`): a pill the frame height tall with a lip under it, 0.1 × its height
(3.5 px; 5 px for the big button).

| Kind | Face | Lip | Ink |
|---|---|---|---|
| Quiet (Cancel, Open, Close) | `kThemeBoard` | `kThemeSandDeep` | ink |
| The one action that matters (coral) | `kThemeSun` | `kThemeSunDeep` | ink |
| Danger (Quit, Delete, Yes on a quit question) | `kThemeCoral` | its shade 0.8 | paper |
| Other (Discord, Import) | its colour | its shade 0.8 | `theme_ink_on` |

States: hovered, it lifts off its lip by 60 % of the lip and brightens (a quiet one's edge turns lagoon); pressed, it
sinks onto the lip; keyboard/controller focus, a 3 px `kThemeLagoonDeep` edge; disabled, the disabled colours. Its
width is the label's plus padding, at least 120 px in a footer.

**Big button** (Play): the coral button 64 to 80 px tall, label in Fredoka ×0.9 with the filled play triangle; during an
auto-start countdown it stays lifted with the countdown on a second, soft line.

**Switch** (every on/off, `theme_switch`): a pill track 56 × 30 px at the control's right, dodo green when on and
`kThemeDim` when off, a cream knob 3 px in with a soft shadow sliding across (eased like hover), a small green check on
the knob when on. A click or A flips it, left / right set it; keyboard or controller focus draws a lagoon ring.

**Check mark** (on/off inside a card or tile): the toggle chip's mark alone, a square the frame height wide.

**Dropdown, slider, text field.** Paper, 1.5 px `kThemeSandDeep` edge, pill rounding; the dropdown's arrow box the
same colour as its frame. Hover: the pointing hand and a lagoon edge fading in; focus: a `kThemeLagoonDeep` edge. A
slider's grab is `kThemeLagoon` (`kThemeLagoonDeep` held). A value wider than the box ends in "…".

**Row** (`setting_line` in the launcher, `row` in F1): 52 px apart. The name at the left in ink; the control at the
right in 45 % of the column (at most 360 px), under the name when the column is narrower than 560 px. In the launcher
the description is the footer's explanation while the row is lit (under the name inside a popup, over the footer); F1
keeps it under the name (a phone has no hover to light a row). "Applies after a restart" under the name in bell
darkened to 78 %. No divider between rows.

**Focus bar** (`theme_focus_bar`): under the lit row: hovered, or holding the focus while a keyboard or controller drives
(`theme_nav_driving`). `kThemeAccentPale`, rounding 14, with a 4 px coral tab 8 px in from its left end.

**Values**:

- **A choice** (`choice_value`, `theme_value`): its value right-aligned in ink; while the row is lit, chevrons either
  side (coral under the pointer). A chevron or left / right steps through the choices; a click or A opens the list
  (`theme_choice_list`): a paper panel with a sand edge under the value, the choices a frame height + 6 px apart, the
  current one marked with a coral dot, the one hovered or focused on the focus bar, at most eight shown before it
  scrolls. A value wider than its room ends in "…" with the full text on hover.
- **On / off**: the switch.
- **A text field, a slider, a dropdown** (F1): ImGui's in the screen's colours (fields paper), a lagoon edge under
  keyboard or controller focus.
- **A button** in a row: as wide as the control column.

**Home's list**: rows (`action_card`): a tinted icon disc (radius 18 px), the name, a chevron at the right; lit, the
focus bar under it and its description in the footer, also for an action that is off (it says why).

**Chip** (a fact that may open something: version, add-ons, save file, mods): 38 px tall, rounding 12, paper with a
1.5 px sand edge, a coloured disc (radius 12 px) with a white icon, the text in Nunito ×0.86; a small leaf-green dot
on the disc when it is live. A clickable chip takes a lagoon edge on hover and gives 1.5 px under the pointer. Chips in
a group form two columns meeting at the middle, or one centred column when they do not fit.

**Card** (a large choice: set up, choose a folder): sand with a 4 px `kThemeSandDeep` lip, rounding 22 to 26, a
coloured disc (radius 34 px) with a white icon, title in Fredoka ×0.85, description; paper when hovered, lagoon edge
when focused, an arrow circle at the right.

**Tile** (an item in a popup: a save file, a mod): the chip's colours. The chosen or enabled one is `kThemeLeafPale`
with a 1.5 px `kThemeLeaf` edge and a filled check; the others paper with a sand edge and an empty ring. Hover: a
lagoon outline.

**Tabs** (`theme_tabs`, the launcher's Home, Settings, Online and Credits): on the header band, right-aligned, one
pill 44 px tall per page. The open one is cream with its icon and name in dodo green; the others are their icon alone in
cream at 60 %, a faint cream pill when hovered. Caps with the shoulder keys' names (PgUp / PgDn, LB / RB, L1 / R1,
L / R) at either end: a click on one, or the key, opens the tab before or after, going round.

**F1's page list**: a column of rows 52 px tall at the left of the page (a row along the top when narrow), each a
tinted badge and the page's name in ink. The open page's row is dodo green with a cream badge and cream name; hovered
rows turn pale coral; focus a lagoon edge (coral on the open one). The shoulder caps above it are paper pills turning
pale coral while held.

**Steps** (a setup's progress): the tabs on the header without caps or clicks, one per step; the current one cream
with its name, the ones done a leaf-green disc with a cream check.

**Status**: a small disc in leaf (ok), bell (warning), coral (error) or `rgb(218, 204, 168)` (empty) with a white
check, warning or cross; the text beside it in the matching deep colour.

## Popups and notices

**Popup**: a paper card (window rounding × 1.4) over dodo green dimmed to 45 %. At the top, a coloured disc (radius 18 px)
with the subject's icon and the title in Fredoka ×0.8; then the text in soft ink, the content (tiles in a paper panel),
and the buttons at the bottom: actions at the left, Close (quiet) at the right. It fades in over 0.18 s; its items
settle 6 px into place one after the other, 30 to 40 ms apart. Escape or the controller's B closes it.

**Notice pill** (a short message, a new release): paper with a 1.5 px sand edge, a coloured disc with an icon, the
text in ink; a release notice carries its coral button. In the launcher it sits in the header between the brand and
the tabs and falls back to Home when there is no room. The first-start hint over the game is dodo green with a cream
disc and cream text.

## Motion

| What | How |
|---|---|
| Hover | Eased toward 1 or 0 at 18 per second (about 0.1 s), per item (`theme_hover`) |
| Switch on/off | The knob slides and the track's colour fades, eased at 14 per second |
| Press | At once: the face sinks onto its lip |
| Popup | 0.18 s fade in, decelerating; items settle 6 px with a 30 to 40 ms stagger |
| A screen opening in the game | Slides 18 px up into place, decelerating |

While anything eases, the screen keeps drawing at full rate (the launcher's `pages_busy`).

## Interaction

- **The pointing hand** over everything clickable; never over plain text.
- **Focus** shows only for the keyboard or a controller (`theme_nav_focused`), not after a mouse click. **One thing
  lit**: while a keyboard or controller drives (`theme_nav_driving`), the focused row; else the one under the pointer.
- **Controllers**: up / down move through the page's items in reading order; left / right move to an item beside the
  focused one, or change the focused value (`theme_value_step`); A activates; B or Escape goes back (the launcher:
  Home from Settings, Online and Credits; the setup's page before; Stop while a setup or preparation runs) or closes
  the screen or popup on top; L / R (PgUp / PgDn) change the tab; the controller's minus is Quit.
- The launcher's language is a row: first on Settings, last on the welcome page.

## Layout

- Sizes are design pixels × `theme_scale` (1280 × 720 base; the shorter side decides; a portrait window is laid out on
  its width).
- Below an aspect of 1.2 (portrait), two-column parts stack: panels above lists, F1's page list along the top.
- Spacing: 12 px between items; 22 to 26 px between columns; 14 to 26 px padding inside panels.
- A page's own buttons (Next, Start, Retry, Open the game's folder) sit in a line at its end, after a rule, a note on
  why one is off at the left; the footer only says what the keys do.
- A page that overflows by under 12 px does not scroll.

## In code

`runtime/src/ui/theme.h` holds the shared parts for every menu (the launcher and the game):

| | |
|---|---|
| `theme_apply_style` | ImGui's colours and roundings for this design |
| `theme_build_fonts`, `theme_set_embedded_fonts`, `theme_set_embedded_icons` | The fonts and the icon font |
| `kTheme*`, `theme_shade`, `theme_mix`, `theme_ink_on` | Colours |
| `theme_emblem`, `theme_brand` | The Project Dodo emblem (the icons': `tools/make_emblem.py`), and with its name |
| `theme_header`, `theme_tabs`, `theme_tabs_width` | The header band and its tabs or steps |
| `theme_focus_bar`, `theme_rule` | The lit row's bar, a section heading's rule |
| `theme_switch`, `theme_value`, `theme_choice_list` | On / off, a choice's value and its list |
| `theme_nav_driving`, `theme_value_step` | Which item is lit; left / right on a value |
| `theme_key_guide`, `theme_key_guide_width` | The footer's key guides |
| `theme_button`, `theme_hover`, `theme_nav_focused` | Buttons and states |
| `theme_icon` | Icons |
| `theme_leaf`, `theme_stitch`, `theme_dashes`, `theme_lip` | Older parts, kept for the lips and the in-game overlays |

The launcher's rows (`setting_line`, `choice_value`, `on_off_row`, `choice_row`, `button_row`, `section_line`,
`note_line`), header (`card_header`) and footer (`footer`) are in `launcher/pages.cpp`; F1's rows, switches and page
list in `runtime/src/ui/settings.cpp`. A new control used in more than one place moves to `theme.h`.

## Checklist for a new screen or control

- [ ] Only `kTheme*` colours and their derived shades; deep green ink; one coral action.
- [ ] Fredoka for titles, Nunito for text, the sizes above; every string translated (at least en, pt-BR and es).
- [ ] Lucide icons through `theme_icon`, on a tinted badge, a solid disc or paper; Play filled.
- [ ] Settings as rows in one column, the focus bar under the lit one, its explanation in the footer (launcher).
- [ ] Switches for on/off, values stepped with left / right, section headings with the coral rule.
- [ ] Hover eases with the pointing hand; focus is a lagoon edge for keyboard and controller only; press sinks.
- [ ] Works with a controller (reading order, A, B, L/R) and closes with Escape / B; the footer's guides say so.
- [ ] Fits at 1280 × 720 and in portrait (360 × 480); no sliver of scrolling.
