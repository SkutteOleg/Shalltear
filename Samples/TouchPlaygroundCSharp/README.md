# Touch Playground (C#)

The mobile sample with C# scripts. Same scenes/UI/assets as the C++ sample, its module replaced by the 7 scripts in `Assets/Scripts` (no namespace, type names matching the scene files).

## Running it

Open the folder from the Project Hub (**Add Existing...**). The editor compiles the scripts on first open. Same profiles as the C++ sample. `StatusBoard.cs` reads the battery level through JNI (unsafe code allowed in this project).

From a terminal: `Shalltear --project Samples/TouchPlaygroundCSharp --index --build Emulator --run` (index -> build -> start on the running emulator).
