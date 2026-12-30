# Editor Tools

Plugin id `editor-tools`. ESWC, Sunrise, Original, TMNF and TMUF, solo-only, live toggle, off by default. Tools for whole areas of blocks in the track editor.

It works only while the track editor is open: not in a race or a test drive, not online, and not with Competition Patch loaded. The tracks are normal tracks, nobody needs the plugin to load them. With *Blocks in the way: Overlap* you can place blocks into each other; such a track also loads without the plugin, but the game's own editor would not have allowed it.

## How to use it

1. Switch the plugin on in the menu (`Insert`) and open the track editor. The tools are at the left edge, `Ctrl+E` folds them.
2. **Mark** (`Ctrl+B`), then click two corners, or drag. The corner is the block under the pointer, also in the air; without a block it is the editor's cursor.
3. Use a tool on the area. Paste shows the blocks at the cursor with a frame around them: green fits, yellow replaces, red is outside the map. **Keep**, **Replace** and **Overlap** say what happens with blocks in the way. The middle of the copy is at the cursor. The game's own key for turning a block turns the copy around it. A click places it and marks it, so Turn, Mirror and Move go on with it. While you mark or paste, your chosen block is off the cursor.

| Key | Tool |
|---|---|
| `Ctrl+B` | Mark |
| `Ctrl+X`, `Ctrl+C`, `Ctrl+V` | Cut, copy, paste |
| `Ctrl+Z`, `Ctrl+Y` | Undo, redo (the game's own) |
| `Ctrl+F` | Fill with the chosen block |
| `Ctrl+Del` | Clear |
| `Ctrl+F7`, `Ctrl+F8` | Position 1, position 2 |
| `Ctrl+T` | Command line |
| `Ctrl+E` | Fold or unfold the tools |

All keys can be changed in the menu's *Hotkeys* list.

## Command line

`Tab` completes commands and block names. The main commands:

| Command | What it does |
|---|---|
| `//set <block>`, `//replace [old] <new>`, `//clear` | Fills, swaps, empties the area |
| `//walls`, `//outline`, `//line <block>` | Four sides, all sides, from position 1 to position 2 |
| `//move [n] [dir]`, `//stack [n] [dir]` | Moves or repeats the blocks |
| `//turn [90]`, `//mirror [dir]` | Turns the area around its middle, or mirrors it |
| `//rotate [90]`, `//flip [dir]` | The same for the copy |
| `//sphere`, `//cyl`, `//pyramid` and `//hsphere`, `//hcyl`, `//hpyramid` | Shapes, solid or hollow, around the block placed last |
| `//expand`, `//contract`, `//shift [n] [dir]` | Changes the area only |
| `//count`, `//distr`, `//size`, `//blocks [word]` | Counts blocks, lists names |
| `//help` | All commands |

`<block>` can be a mix: `50%name,50%other`. `hand` is the chosen block, `air` is nothing. Directions: north, east, south, west, up, down.

## Limits

- The game decides whether a block may stand somewhere. A refused block is named with its place and the game's reason. **Move** then changes nothing at all.
- Roads are joined the way they were in the original. **Fill** joins roads only in an area one cell wide, like a road drawn with the mouse.
- A curved or slanted block needs its mirror image among the game's blocks. Blocks without one are left as they are.
- Puzzle and the terrain editor place blocks by other rules, the tools stay off there.
- If the game reports an error while a tool works, the tools stop until you open a track again, and the log says where it happened. Do not save over your track then.
