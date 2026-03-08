# VCV Rack Module UI Design Guide

Reference guide for designing module UIs following VCV Rack conventions, based on analysis of the [Fundamental](https://github.com/VCVRack/Fundamental) plugin source code.

## Architecture Overview

```
ModuleWidget (e.g., BridgeWidget)
  ├── Panel (SVG, set via setPanel())
  ├── Screws (ThemedScrew, 4 corners)
  ├── Params (knobs, buttons — via addParam())
  ├── Inputs (via addInput())
  ├── Outputs (via addOutput())
  ├── Lights (via addChild())
  └── Custom displays (via addChild())
```

## Panel Design

All static visual content (labels, titles, decorative lines, background) goes in the **SVG panel file**. The C++ code only handles dynamic/runtime content.

### SVG text must be converted to paths

VCV Rack uses **NanoSVG** to render panels, which does **not** support `<text>` elements — they are silently ignored. All text in SVG panels must be converted to `<path>` outlines.

**Workflow:** Edit source SVGs in `res/src/` with `<text>` elements for easy editing. The build system converts them automatically:

```bash
make svg          # Convert all res/src/*.svg -> res/*.svg (text to paths)
make              # Build C++ (does not auto-convert SVGs)
```

Source SVGs live in `res/src/`, output SVGs in `res/`. The conversion script (`scripts/convert-svg.sh`) runs headless Inkscape to convert text to paths and strips Inkscape metadata.

For **dynamic/runtime text** (values that change), use C++ `drawLayer()` with NanoVG font rendering instead.

```cpp
// Single theme
setPanel(createPanel(asset::plugin(pluginInstance, "res/MyModule.svg")));

// Light + dark theme
setPanel(createPanel(
    asset::plugin(pluginInstance, "res/MyModule.svg"),
    asset::plugin(pluginInstance, "res/MyModule-dark.svg")
));
```

Panel width is in mm: 1HP = 5.08mm. Standard height = 128.5mm.

## Positioning

All positions use `mm2px()` to convert millimeters to pixels:

```cpp
addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(10, 30)), module, MyModule::MY_KNOB));
```

## Lights / LEDs

Use the built-in Light widget system. Never draw LEDs manually with NanoVG.

### Standalone indicator lights

```cpp
addChild(createLightCentered<SmallLight<GreenRedLight>>(
    mm2px(Vec(10, 20)), module, MyModule::STATUS_LIGHT));
```

### Light-integrated buttons

```cpp
// Bezel button with LED
addParam(createLightParamCentered<VCVLightBezel<WhiteLight>>(
    mm2px(Vec(10, 50)), module, MyModule::MY_BUTTON, MyModule::MY_LIGHT));

// Toggle latch with LED
addParam(createLightParamCentered<VCVLightLatch<MediumSimpleLight<WhiteLight>>>(
    mm2px(Vec(10, 50)), module, MyModule::MY_PARAM, MyModule::MY_LIGHT));
```

### Light sizes

- `TinyLight<T>` — smallest
- `SmallLight<T>` / `SmallSimpleLight<T>` — small
- `MediumSimpleLight<T>` — medium (used in buttons)
- `LargeSimpleLight<T>` — large

### Light colors

- `WhiteLight` — single white
- `GreenRedLight` — dual color (2 light IDs)
- `RedGreenBlueLight` — RGB (3 light IDs)
- Custom: subclass `GrayModuleLightWidget`, call `addBaseColor()`

### Setting brightness in process()

```cpp
// Direct on/off
lights[MY_LIGHT].setBrightness(isActive ? 1.f : 0.f);

// Smooth animated fade
lights[MY_LIGHT].setSmoothBrightness(value, args.sampleTime);
```

## Custom Display Widgets

For dynamic text, waveforms, or any runtime-drawn content, create a dedicated display widget.

### Base class choice

| Base class | Use when |
|------------|----------|
| `widget::Widget` | Text floats over the existing SVG panel (transparent background) |
| `LedDisplay` | Self-contained display area with dark rounded-rect background |

### The draw() vs drawLayer() split

| Method | Purpose | Visual behavior |
|--------|---------|-----------------|
| `draw()` | Non-emissive content (backgrounds, dim elements) | Dims with room brightness |
| `drawLayer(_, 1)` | Emissive/illuminated content (lit text, active indicators) | Glows in dark room mode |

**Always call the parent's `drawLayer()` at the end.**

### Example: transparent text overlay

```cpp
struct MyDisplay : widget::Widget {
    MyModule* module = nullptr;
    std::string fontPath;

    MyDisplay() {
        fontPath = asset::system("res/fonts/ShareTechMono-Regular.ttf");
    }

    void drawLayer(const DrawArgs& args, int layer) override {
        if (layer == 1) {
            std::shared_ptr<window::Font> font = APP->window->loadFont(fontPath);
            if (!font || font->handle < 0) {
                Widget::drawLayer(args, layer);
                return;
            }

            nvgFontFaceId(args.vg, font->handle);
            nvgFontSize(args.vg, 14);
            nvgTextAlign(args.vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
            nvgFillColor(args.vg, nvgRGB(0xe0, 0xe0, 0xe0));

            std::string text = module ? module->getDisplayText() : "";
            nvgText(args.vg, box.size.x / 2, box.size.y / 2, text.c_str(), NULL);
        }
        Widget::drawLayer(args, layer);
    }
};
```

### Example: display with dark background (LedDisplay)

```cpp
struct MyDisplay : LedDisplay {
    MyModule* module = nullptr;
    std::string fontPath;

    MyDisplay() {
        fontPath = asset::system("res/fonts/DSEG7ClassicMini-BoldItalic.ttf");
    }

    void drawLayer(const DrawArgs& args, int layer) override {
        if (layer == 1) {
            std::shared_ptr<window::Font> font = APP->window->loadFont(fontPath);
            if (!font)
                return;

            nvgFontFaceId(args.vg, font->handle);
            nvgFontSize(args.vg, 16);
            nvgFillColor(args.vg, SCHEME_YELLOW);
            nvgTextAlign(args.vg, NVG_ALIGN_RIGHT);

            float value = module ? module->displayValue : 0.f;
            std::string text = string::f("%.1f", value);
            nvgText(args.vg, box.size.x - 5, 20, text.c_str(), NULL);
        }
        LedDisplay::drawLayer(args, layer);
    }
};
```

### Adding a display to the ModuleWidget

```cpp
MyDisplay* display = createWidget<MyDisplay>(mm2px(Vec(0.f, 38.f)));
display->box.size = mm2px(Vec(30.f, 20.f));
display->module = module;
addChild(display);
```

Coordinates inside `drawLayer()` are relative to the display widget's own origin, not the panel.

## Font Loading Rules

1. Store only the **font path** as a member (string, set in constructor)
2. Call `APP->window->loadFont(fontPath)` **inside every draw/drawLayer call**
3. Always check `if (!font) return;` — fonts may not load in headless mode
4. **Never** cache the `shared_ptr<Font>` as a member variable

### Available system fonts

- `res/fonts/ShareTechMono-Regular.ttf` — monospace, general purpose
- `res/fonts/Nunito-Bold.ttf` — sans-serif, labels
- `res/fonts/DSEG7ClassicMini-BoldItalic.ttf` — 7-segment display

## Themed Components

Fundamental uses themed variants that adapt to light/dark panels:

```cpp
addChild(createWidget<ThemedScrew>(Vec(RACK_GRID_WIDTH, 0)));
addInput(createInputCentered<ThemedPJ301MPort>(mm2px(Vec(10, 100)), module, MyModule::MY_INPUT));
addOutput(createOutputCentered<ThemedPJ301MPort>(mm2px(Vec(10, 115)), module, MyModule::MY_OUTPUT));
```

## Module Browser Preview

When `module == nullptr` (shown in the module browser), display widgets should handle the null case gracefully — typically by showing nothing or a default value:

```cpp
float value = module ? module->displayValue : 0.f;
```

## Color Scheme Constants

Rack provides built-in color constants:

- `SCHEME_YELLOW`, `SCHEME_RED`, `SCHEME_GREEN`, `SCHEME_BLUE`, `SCHEME_WHITE`
- Custom colors via `nvgRGB(r, g, b)` or `nvgRGBA(r, g, b, a)`
