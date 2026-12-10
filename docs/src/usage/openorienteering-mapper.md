# OpenOrienteering Mapper

Blaze writes `map.omap` into each tile's output folder and into `combined/`. Open it in [OpenOrienteering Mapper](https://www.openorienteering.org/apps/mapper/) to start drawing the map.

## What's in the map

- **Symbols:** the ISOM 2017-2 (forest) or ISSprOM 2019-2 (sprint) symbol set, chosen by [`render.map_spec`](configuration.md#render). The sets are derived from Mapper's own and checked against the IOF specifications.
- **Objects:** contours (101, 102 index, 103 form lines), slope lines (101.1, 102.2 or 102.1 in sprint maps, 103.1), streams (304, or 305 in sprint maps) and vegetation (403–410). Each GPKG layer whose name starts with a symbol code (`101_Contour`, `405_Forest`, …) is drawn with that symbol. Other layers are left out.
- **Scale:** the map is at `render.scale`. At larger scales than the set's (ISOM 1:15 000, ISSprOM 1:4 000), every symbol is enlarged in proportion, as the specifications say: 150 % for a 1:10 000 forest map, 133 % for a 1:3 000 sprint map.
- **Georeferencing:** the data's coordinate system, with the reference point at the centre of the data. The map is turned to magnetic north, using the declination from the World Magnetic Model (WMM2025) at the reference point on the day of the export. See `Map > Georeferencing…`.
- **Curves:** contours and form lines are smooth curves, as Mapper's own smoothing makes, within 0.1 mm of the traced line.
- **Templates:** Blaze's images behind the map: `final_img_vector`, `final_img`, `vege_color`, `ground_intensity`, `slope` and `fine_slope`. Only fine slope is shown at first: it is the one to draw cliffs, knolls and form lines from. Show the others in `Templates > Template setup window`. They are found next to the map, so move the folder as a whole.

## Form lines

Blaze traces a form line at every form line height. With [`render.select_form_lines`](configuration.md#render) on, it keeps them only where ISOM 103 says to use them, "only where representation would be incomplete with ordinary contours":

- **Not as intermediate contours.** Where a form line runs where an even slope between the contours either side would put it, it is dropped. It is kept where it leaves that line by at least a fifth of the way between the contours (and 0.25 mm on the map): in re-entrants, on spurs, and on terraces and flats between steeper ground.
- **Parallel at the ends.** A kept stretch carries on until it runs along its neighbouring contours again, parallel to them and where an even slope would put it.
- **Minimum length.** Stretches closer than 3 mm are joined. An open form line shorter than two dashes and a gap is dropped.
- **Knolls and depressions.** A closed form line with no contour inside is kept whole if it is at least 1 m high or deep and 1.1 mm across.
- **Flats.** Where the contours either side are more than 1 cm apart on the map (150 m on the ground in ISOM, 40 m in ISSprOM), form lines are kept wherever they run, to show the shape of flat ground.
- **Not across creeks.** A creek shows its own channel. Where a creek on the map crosses a form line, the form line is cut, the bend the creek runs through (its gully) no longer counts as a departure, and each part is kept only if it still shows something by the rules above. A closed form line a creek crosses (a pool in the creek bed) is dropped. On flats, form lines are kept across creeks.
- **One form line between neighbouring contours.** With a form line interval under half the contour interval (say 1.25 m with 5 m contours), only the one that shows the most is kept in any one place.
- **No gaps in re-entrants.** ISOM 103: "The gaps between the form line dashes must be placed on reasonably straight sections". In `map.omap`, each re-entrant of a form line is a dash point, so Mapper puts a dash there rather than a gap. A re-entrant is where the line turns at least 45° towards lower ground along the length of one dash, however many points the bend is drawn with; its dash point is at the tip, the point furthest into the hill. Spurs keep their gaps.

The distances are in mm on the map at the specification's scale (1:15 000 or 1:4 000), so they cover the same ground whatever `render.scale` is.

## Slope lines

"A depression has to have at least one slope line" (ISOM 101). With [`render.slope_lines`](configuration.md#render) on, each closed contour or form line around lower ground gets one, on the inside where there is most room (`slope_lines.gpkg`, and in `map.omap`). Elsewhere slope lines are optional, and Blaze leaves them out.

Each slope line is a point with an `azimuth` field: the direction it points, in degrees clockwise from grid north. Index contours get 102.2 in ISOM, or 102.1 in ISSprOM. Mapper's import can't turn points, so the slope lines are left out of `map.gpkg`: copy them from `map.omap` into an existing map.

## Importing into an existing map

To add Blaze's data to a map you already have, use `File > Import…` on `map.gpkg` (or `contours.gpkg`, `vegetation.gpkg`). Mapper reads the `.crt` file of the same name to give each layer its symbol.
