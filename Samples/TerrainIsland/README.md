# Terrain Island

The terrain sample. Island of 2 by 2 tiles (512 m a side) with 6 layers, grass, a few hundred trees with colliders, and a plateau with a hole into a lit cave. Player walks over it with WASD/the left stick.

## Running it

Open the folder from the Project Hub (**Add Existing...**). The editor compiles the module on first open. Until it has, `Island.scene` reports its `IslandPlayer` row as an unloaded type. Play `Island.scene` (the hole is on the plateau east of the start). Profiles: Default (this desktop), Web (a page folder for a web server).

Where each part is: the terrain asset `Assets/Terrain/Island.slterrain` (tiles in `Assets/Terrain/Island`, layers in `Assets/Terrain`), the tree prefab `Assets/Prefabs/Tree.prefab` (2 LOD levels, a capsule collider on the trunk), the Terrain Viewer on the player (pages + collision loaded around it).
