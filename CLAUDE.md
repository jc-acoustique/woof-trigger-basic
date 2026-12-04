# Woof Trigger Basic

Source code of an audio plugin (JUCE 8, CMake): a drum trigger that plays dog barks.

- When the user asks to build, install, compile or "make it work in my DAW": follow [BUILD_WITH_CLAUDE_CODE.md](BUILD_WITH_CLAUDE_CODE.md).
- When the user asks to modify the plugin: explain what you will change before editing, keep the licence in
  [LICENSE](LICENSE) (personal, non-commercial use only; no selling), and give a modified build a different `PRODUCT_NAME` and `PLUGIN_CODE` in
  `CMakeLists.txt` so it does not replace the original in the DAW.
- When the user asks for their own interface: replace `createEditor()` in `source/PluginProcessor.cpp` (it returns the
  standard JUCE panel). The parameters are in `apvts`; the interface hooks (`requestPreview`, `barkCounter`,
  `inputPeak`, `barkPlaying`) are described in `source/PluginProcessor.h`. Keep the audio code unchanged unless asked.
