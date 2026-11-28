# Touch Playground

The mobile sample: a menu and 4 small scenes, each with what a phone adds. Finger Paint paints a dot under each finger. Tilt Ball rolls a ball the way the phone tilts, with a buzz and a sound at each wall. Name and Safe Area takes a name from the soft keyboard and keeps its HUD clear of notches. Device Status shows an HTTPS answer, the GPU, the frame time and the battery.

## Running it

Open the folder from the Project Hub (**Add Existing...**). On a desktop the mouse paints and a drag tilts the table. Build the Phone profile for a phone, Emulator for the x86_64 emulator. PhoneLibraries builds through Gradle, the one that compiles `Android/src/` (the battery level comes from that Java class).

From a terminal, `Shalltear --project Samples/TouchPlayground --index --compile --build Emulator --run` indexes the assets, compiles the module, builds the game and starts it on the running emulator.
