A Generator layer holds a program's cached output as glyph cells with foreground and background colours.

Change parameters and Run below; painting tools cannot edit the output.

The cached cells composite like a Cells layer and export in the visible composite. Opening or exporting does not run the generator.

File > Open Scene... opens a Python scene as one Generator layer per scene layer, after asking to run it.

File > New from Scene... asks for a time of day (dawn, day, dusk or night), the canvas's width (80 or 120 columns) and rows, a horizon row and which bands to start with: sky, sun or moon, stars, mountains, tree lines, ground and water. OK opens a new untitled canvas with one Generator layer per band, bottom first: Sky, Sun or Moon, Stars, Mountains, Tree line (far), Tree line (mid), Tree line (near), Ground and Water. Sky, sun, moon and stars are above the horizon row, trees and mountains stand on it, and ground and water start there. Stars start checked at dusk and night. It asks nothing about running them when Blockwright's own command-line program is found beside it; if it is not, it asks before running the first one found on your PATH, and No creates nothing. Each layer's form changes it as for any Generator layer. Cancel changes nothing. It is refused while another generator runs.

Layer > Add Generator Layer... adds one generator from a directory holding a generator.json, above the active layer, after asking to run it. One Undo removes it. Its next run asks again unless the project's generators are already trusted.

A smart prefab in the Library dock (a sky, a star field) adds a Generator layer when you double-click it, or at the cell where you drop it on the canvas. It sits above the active layer, runs once and needs no question; One Undo removes it. Its form starts at the entry's values. It is refused while another generator runs.
