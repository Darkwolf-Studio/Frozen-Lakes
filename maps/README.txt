Custom lake coverage

To build ice for a changed shoreline, follow ../Assets-Build.txt from the source root. In the map generation step, add each water or terrain plugin and its required non-official masters with --override, in load order.

  $terrainPlugin = Read-Host 'Full path to the terrain plugin'
  Run-Python maps\generate.py --data $gameData --out $mapFile --override $terrainPlugin

To add a lake on a cell water plane, pass --basins .\more-lakes.json to the same command. The file contains an array of basin definitions. An example for a custom worldspace is

  [{"world":"Example.esm|0x800","worldEditorID":"ExampleWorld","name":"North Lake","seed":[12,18],"bounds":[2,12,28,36],"climate":"cold"}]

The seed is an open-water grid coordinate. Each grid step is 320 game units. Optional bounds give the minimum X, minimum Y, maximum X and maximum Y, in that order. Choose a climate of mild, cold or arctic. Keep the basin name stable across updates. The name, defining plugin and local worldspace FormID determine the basin ID.

Run the remaining mesh and plugin build steps after changing coverage. verify_map.py checks the original lakes and river exclusions. If the patch changes one of its sample points, check the newly mapped shoreline there. Coverage.json lists the tile count for each original basin.

Lake tables

FrozenLakes.tsv records mapped tiles, water heights, worldspaces and any placed-water references. FrozenLakeEdges.tsv records river outlets. FrozenLakeBasins.tsv records each tile's basin, climate and shore rank. A rank near 0 freezes earliest, usually next to a bank or island. A rank near 255 freezes last. The geometry builder uses the same footprint for walkable ice, distant ice, seasonal edges and openings.

In FrozenLakeBasins.tsv, # bank comments identify extra tiles that tuck the ice under the shoreline. They inherit the earliest adjacent freeze rank and do not count toward lake depth or shift the timing of the other tiles.
