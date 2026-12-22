# Privateer 2's ship models: tools

The user, 2026-12-22: "figure out how to reassemble the shipped ships to make Kilrathi ships" (a heavy fighter like a
Jalthi or Krant, a Dralthi), from the game's own models; `ml1b_d1` "with the wings turned backwards is an excellent
krant candidate... the texture would need to be earthy brown and some red painted highlights"; `pr2b_d1` "could be a
good dralthi standin...the 1/3 of the front would have to be brought back then the wings repeated twice in a row".

* `big.py SPACEGEO.IFF work/geo`, `big.py SPACETEX.IFF work/tex`: the two EA BIGF archives unpacked.
* `iff.py FILE`: an IFF's tree.
* `br3d.py`: a model (FORM BR3D: `VERS` 40-byte vertices -- x, y, z, u, v, two zeros, the normal --, `FACS` 36-byte
  faces, `FMTS` a 32-byte material name a face, `FORM BMAT` the materials: `MCMP` the pixel map, `MSNM` the shade
  table; the big chunks "Def!" + sizes + zlib), read and drawn (flat).
* `tex.py`: the pixel maps and shade tables (FORM BRPM; a shade table is 256 texel values wide, 64 shades high), a
  Kilrathi shade table made from the flight's palette (brown by brightness, red where the donor has red, orange or
  yellow paint), a textured picture.  The palette: `work/flight.pal`, 768 bytes of 8-bit RGB (the rig's `!vga=`).
* `kit.py`: a new model from pieces of the game's own (a piece: the faces whose centre passes a test; scaled, turned
  about a pivot, moved, mirrored, flipped fore and aft, squashed along its length).
* `armada.py`: Wing Commander Armada's models (DATA.TRE's OBJECTS\*.IFF: `VERT` int32 / 256, `TRIS`/`QUAD` `FACE`),
  for comparing shapes.

In the program: the shapes' table at data 0xB7D04 (32 bytes: three file names, the details' distances), the ship
types at 0xB32C8 (+2 the shape), the nav points at 0xB90E0 (226 of 20 bytes: x, y, z in origin units, eight bytes of
the traffic's make-up).  Nothing here is in the game yet.
