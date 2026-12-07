# Touch Playground

The mobile sample. Menu + 4 small scenes, each with what a phone adds: Finger Paint (a dot under each finger), Tilt Ball (a ball rolled by phone tilt, a buzz + sound at each wall), Name and Safe Area (a name from the soft keyboard, HUD clear of notches), Device Status (an HTTPS answer/GPU/frame time/battery).

## Running it

Open the folder from the Project Hub (**Add Existing...**). The editor compiles the module on first open. On a desktop the mouse paints + a drag tilts the table. Profiles: Phone, Emulator (the x86_64 emulator), PhoneLibraries (a Gradle build, needed for `Android/src/` and its battery level), Bundle (Phone as an app bundle for Google Play, an upload needs Release + an upload key), Web (a page folder for a web server, the name kept in the site's storage).

From a terminal: `Shalltear --project Samples/TouchPlayground --index --compile --build Emulator --run` (index -> compile -> build -> start on the running emulator).
