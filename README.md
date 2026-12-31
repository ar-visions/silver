# silver

<img align="right" src="silver-icon.png" width="192" alt="An Ag chip above Earth">

silver is a programming language and its own build system. It uses
LLVM to compile native apps and libraries.

The idea is to say something once, where it belongs. Define a unit
and you can write it next to a number. Declare a setting and you can
change it from a terminal or the desktop.

[Build silver](#build-silver) · [Language guide](LANGUAGE.md) · [Examples](features/features.ag)

## How many frames?

A shot lasts a tenth of a second. At 24 frames per second that comes
to 2.4 frames. To cover the whole shot, we need three.

Save this as `movie/movie.ag`.

```
import <math.h>
    -lm

scalar sec : f64
scalar fps : i32

func frames [ duration: sec, rate: fps ] -> i32
    return ceil[ duration * rate ]

expect func partial_frame [] -> bool
    return frames[ 24fps 0.1sec ] == 3
```

We defined `sec` and `fps` ourselves. They’re different types, so
silver knows which number is the duration even when the rate comes
first. Commas switch back to matching by position, as in
`frames[ 0.1sec, 24fps ]`.

`ceil` comes straight from C. silver reads the math header with Clang
and links the math library because we put `-lm` under the import.

That’s a complete library. The `expect func` checks that we round up.
Run `silver --test movie` from the folder containing `movie/`.

## Give it a command line

Add an `app` to the same file and the library becomes a program.

```
app movie
    default title    : string [ 'Moonrise' ]
    public  duration : sec [ 10sec ]
    public  rate     : fps [ 24fps ]

    func init []
        log '{title} needs {frames[ duration, rate ]} frames.'
```

```console
$ silver movie
[movie]         Moonrise needs 240 frames.
$ silver movie --duration 12 --rate 30 First Light
[movie]         First Light needs 360 frames.
```

The two `public` fields give the app its options. silver fills them in
before `init` runs. Put the title last. A `default` string takes all
the remaining words, so `First Light` is one title.

## The same idea on the desktop

[Orbiter’s video player](https://github.com/ar-visions/orbiter/blob/HEAD/player/player.ag#L312)
plays raw video at 30 frames per second by default.

```
public [ Launch ] fps : f64 [ 30.0 ]
```

You can change the rate with `--fps 24` or set it in Orbiter before
opening the video. Both controls come from that one line.

[Au](src/Au.c), silver’s runtime, remembers each type’s fields and
methods. At build time [Trinity](trinity/trinity.ag) lists the fields
marked `Launch` in the app’s `.props.agi` file. Orbiter reads that
file to build the player’s settings.

Mark a field `persist` and a Trinity app can keep its value when you
reload the code while the app is running.

## Beyond one file

A module starts with a folder and a main file of the same name,
like `movie/movie.ag`. Its source also tells silver how to build it.

- **Imports** can name a module, a header or a project at a particular
  release. When [Spectra](spectra/spectra.ag#L22-L25) imports the FAAD2
  audio decoder, silver fetches it, builds it with FAAD2’s own CMake
  files and links the library.
- **C and C++** can share the module’s types and fields. Put `movie.c`
  or `movie.cc` beside `movie.ag` and silver compiles them together.
- **Exports** let an app tell the desktop which files it opens.
  An `export func` runs at build time, so you can prepare a lookup
  table once and ship it with the app.
- **Tests** live beside the code they check. silver tests a module
  and its imports before packaging a release.

## Build silver

On Linux or macOS, run these commands from the root of this repository.

```sh
make
export PATH="$PWD/install/bin:$PATH"
```

`make` prepares the toolchain and builds the compiler. The second line
makes `silver` available in the current shell. silver also runs on
Windows and can build apps for iOS and Android.

If you’d like a [project with a Makefile](LANGUAGE.md#using-silver-from-a-separate-project),
run `silver --new movie` where you keep your projects, then `cd movie`.
silver creates `movie/movie.ag` and leaves existing files alone. It
initializes a Git repository only outside an existing one.

| From the project folder | What silver does |
| --- | --- |
| `silver movie` | Build and run the app |
| `silver --build movie` | Build without launching |
| `silver --debug --build movie` | Build the app and its imports for LLDB |
| `silver --test movie` | Test the module and its imports |

silver’s options go before the module name. The app’s go after it.
Once an app has a version and an icon, `--release` tests and packages
it. Only `--publish` creates a local version tag. The module must
export a version, have at least one runnable test and pass them all.

## Explore

[Trinity](trinity/) draws native interfaces with Vulkan and CSS.
[Spectra](spectra/) records and plays audio. [AI](ai/) trains and runs
models on the GPU. The [language tests](features/features.ag) show
each feature in use.

[Orbiter IDE](https://github.com/ar-visions/orbiter),
[Earth’s flight simulator](https://github.com/ar-visions/earth) and the
[console emulators](https://github.com/ar-visions/emulation) share one
silver installation. Keep the projects beside silver and build each
module from the project that contains it.

*for Audrey and Rebecca — succinct code, inspiring more to enjoy the craft.*

[First commit, December 16, 2017](https://github.com/ar-visions/silver/commit/088d76a3f7ccb579c66c5c3b106dea2a0a6bac0d)
· [MIT License](LICENSE) © 2017 Kalen Novis White
