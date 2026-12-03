This small project provides a GUI that allows changing the background image of your AutoHitCounter OBS browser source with one click.

It uses C23 with Raylib 6 for the GUI and file location preparation, and a PowerShell script to invoke a local OBS server (for automatic refreshing) and replace the image in `Overlay.html` upon detecting a change in an intermediary text file (created and written to by the C executable).

It also includes a simple batch script that launches both the executable and the PowerShell script with no CMD window and a VBS wrapper for that batch script to launch it without a CMD window as well.

## Prerequisites

- **AutoHitCounter:** This project is an extension of AutoHitCounter and requires it—specifically [gonlad-x's AutoHitCounterFork](https://github.com/gonlad-x/AutoHitCounterFork) version `1.4.0`. It may not be compatible with the main AutoHitCounter release or other versions (though it likely works). Place the AutoHitCounter executable inside the parent folder of the repo.
- **OBS Studio:** Version 28 or higher is required for the built-in WebSocket server.
- **Hardware / OS:** OpenGL support on your machine is required by Raylib. The project is compiled on an x64-based processor and may not work on other architectures.

## Setup

1. Place the extracted contents of the repo into the same folder as AutoHitCounter and replace `Overlay.html`.
2. Add your images into the `assets/images` directory (supported formats: JPG and PNG; JPG recommended).
3. Add `Overlay.html` as an OBS browser source.
4. *(Optional)* If you want automatic refreshing of the OBS browser source, set up the OBS WebSocket Server:
   1. Inside OBS, open the **Tools** dropdown in the top menu bar and click **WebSocket Server Settings**.
   2. Check **Enable WebSocket server** under *Plugin Settings* and **Enable Authentication** under *Server Settings*.
   3. Note the **Server Port** (default `4455`) and copy the generated **Server Password**.
   4. Configure `changeimage.ps1`: Open it in a text editor. At the very top, you will see a `param()` section—fill in the fields according to the instructions in the comments (and optionally delete the comments marked by # ).
5. Run `hiddenLaunch.vbs` if you don't want any terminal windows open (or `launch.bat` if you don't mind), and enjoy!

## Notes, Extra Features and Disclosures

- Currently, only Windows is supported. A Linux-compatible branch may be added later.
- The C source code and script files are LLM-assisted.
- Do anything you want with the repo.
- Takes up around 40MB of RAM, which increases with added images.
- Window is resizable and layout responsively adjusts.
- Intermediary text files only exist at runtime.
- I recommend having a separate folder for the project, as the PowerShell script deletes all .txt files in its directory just before shutting down.
- Due to hardcoded relative file/folder names and paths, I recommend to not rename any folder or file nor to move anything without changing the script and C code (latter requires recompiling).

## How I Built It

The project was compiled via the copy of Notepad++ (`npp`) shipped with `raylib_installer_v600.exe` (available on the [Raylib 6.0 release devlog](https://raysan5.itch.io/raylib/devlog/1497342/raylib-60-released)). Multi-threaded image loading is supported by the [c11threads](https://github.com/jtsiomb/c11threads) library:

- `c11threads.h` was renamed to `threads.h` and placed into `C:\raylib\w64devkit\include\` (assuming the default Raylib download location).
- `c11threads_win32.c` was renamed to `threads.c` and placed in the same folder as `main.c`.

Below is the NppExec script used to compile the shipped copy (run by opening `main.c` with the bundled Notepad++ and pressing `F6`):

```bat
echo > Setup required Environment
echo -------------------------------------
SET RAYLIB_PATH=C:\raylib\raylib
SET COMPILER_PATH=C:\raylib\w64devkit\bin
ENV_SET PATH=$(COMPILER_PATH)
SET CC=gcc
SET CFLAGS=$(RAYLIB_PATH)\src\raylib.rc.data -s -static -O3 -I. -std=c23 -Wextra -Wshadow -Wunused-parameter -I$(RAYLIB_PATH)\src -Iexternal -DPLATFORM_DESKTOP -L.
SET LDFLAGS=-lraylib -lopengl32 -lgdi32 -lwinmm -lshcore -mwindows
cd $(CURRENT_DIRECTORY)
echo
echo > Clean latest build
echo ------------------------
cmd /c IF EXIST $(NAME_PART).exe del /F $(NAME_PART).exe
echo
echo > Saving Current File
echo -------------------------
npp_save
echo
echo > Compile program
echo -----------------------
$(CC) --version
$(CC) -o $(NAME_PART).exe threads.c $(FILE_NAME) $(CFLAGS) $(LDFLAGS)
echo
echo > Reset Environment
echo --------------------------
ENV_UNSET PATH
echo
echo > Execute program
echo -----------------------
cmd /c IF EXIST $(NAME_PART).exe $(NAME_PART).exe
```
