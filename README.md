# Film Overlook — OpenFX plugin for DaVinci Resolve

A single-node **film look** for DaVinci Resolve: hard S-curve contrast, rich saturated colors with a teal/orange split, bright bloom with warm halation, and heavy chromatic film grain. Built for that over-contrasted, gritty "edit" aesthetic.

![preview](docs/preview.png)
<!-- Add your own before/after screenshots to docs/ -->

## Features

- **Tone** — S-curve contrast around an adjustable pivot, plus black crush.
- **Color** — saturation, vibrance, and separate shadow/highlight tinting (teal / orange by default).
- **Bloom** — multi-level glow with threshold, size and warmth controls, plus a separate red-orange **halation** layer.
- **Grain** — adjustable size, chroma (mono → colored noise), and separate shadow/highlight response. The grain pattern changes every frame.
- **Look** — soft diffusion, vignette, and a master Mix slider.

## Parameters

| Group | Parameter | Default | Description |
|---|---|---|---|
| Tone | Contrast | 1.6 | Steepness of the S-curve |
| | Pivot | 0.45 | Point the contrast is centered on |
| | Black Crush | 0.04 | Crushes the darkest values |
| Color | Saturation | 1.5 | Overall saturation |
| | Vibrance | 0.3 | Extra boost for dull colors |
| | Shadow Tint / Amount | teal / 0.5 | Tint applied to shadows |
| | Highlight Tint / Amount | orange / 0.5 | Tint applied to highlights |
| Bloom | Threshold | 0.65 | Brightness where glow starts |
| | Intensity | 1.5 | Glow strength |
| | Radius | 55 | Glow size (0–100) |
| | Warmth | 0.4 | Warm tint of the glow |
| | Halation / Color | 0.5 / red-orange | Wide red-orange halo around highlights |
| Grain | Amount | 0.6 | Grain strength |
| | Size | 2.0 | Grain size in pixels |
| | Chroma | 0.6 | 0 = monochrome, 1 = fully colored noise |
| | Shadow / Highlight Response | 1.1 / 0.5 | How strong grain is in dark / bright areas |
| | Animate / Seed | on / 0 | Per-frame variation and base seed |
| Look | Softness | 0.2 | Light diffusion |
| | Vignette Amount / Radius / Softness | 0.4 / 0.5 / 0.6 | Vignette controls |
| | Mix | 1.0 | Blend with the original image |

## Requirements

- **DaVinci Resolve Studio** (third-party OpenFX plugins do not load in the free version)
- Windows 10/11, x64
- To build from source: Visual Studio (C++ desktop workload), CMake 3.15+, and the OpenFX SDK. DaVinci Resolve ships one in `C:\ProgramData\Blackmagic Design\DaVinci Resolve\Support\Developer\OpenFX`.

## Install

Download the release, then copy `FilmOverlook.ofx.bundle` to:

```
C:\Program Files\Common Files\OFX\Plugins\
```

(administrator rights required), and restart Resolve. The plugin appears on the Color page under **OpenFX → Film Overlook**.

## Build from source

```bat
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DOFX_SDK_DIR="C:\ProgramData\Blackmagic Design\DaVinci Resolve\Support\Developer\OpenFX"
cmake --build build --config Release
```

Use the generator name that matches your Visual Studio (`Visual Studio 18 2026` for VS 2026). The result is `build/FilmOverlook.ofx.bundle`. Run `install.bat` as administrator to install it.

## Usage tips

- Put the plugin on the **last node**, after your base grade. It works on the pixel values it receives, so thresholds and contrast behave best in a Rec.709 timeline. In ACES / DaVinci Wide Gamut you will need to retune them.
- Bloom too weak → lower **Threshold** or raise **Intensity**.
- For gritty, colored noise in the shadows → raise Grain **Amount** and **Shadow Response**, keep **Chroma** above 0.5.
- Use **Mix** to dial the whole look back.

## Limitations

- CPU-only; not real-time at 4K. Use Render Cache on heavy timelines.
- Windows only (the code is portable OpenFX, but only the Windows build is set up).
- 32-bit float RGBA only.

## License

MIT (see `LICENSE`). The OpenFX Support library is © its authors under the BSD license and is **not** included in this repository.

---

## Кратко по-русски

**Film Overlook** — OFX-плагин для DaVinci Resolve Studio, который за одну ноду даёт «киношный» стиль: жёсткий контраст, насыщенные цвета (teal/orange), яркий bloom с halation и крупное цветное плёночное зерно, меняющееся каждый кадр.

**Установка:** скопируй `FilmOverlook.ofx.bundle` в `C:\Program Files\Common Files\OFX\Plugins\` (нужны права администратора) и перезапусти Resolve. Плагин будет на странице Color в OpenFX → Film Overlook.

**Сборка:** см. раздел Build from source. Нужны Visual Studio, CMake и OpenFX SDK из папки Resolve.

**Совет:** ставь плагин последней нодой, после базовой коррекции, в проекте Rec.709.
