# Game FPS and screen refresh

- **Graphics → Game Fps** limits original game frames. **Default** leaves the game uncapped by this setting.
- **Screen → Refresh Rate** sets the output ceiling for frame generation. It does not multiply the game FPS setting or force the panel to run at a particular rate. Android and the panel can still display fewer frames.
- With Game Fps at 30 and generation at ×4, a 120 Hz screen ceiling allows up to 120 combined FPS. Change the ceiling to 60 Hz and the same game can still run at 30 FPS, but the generated output is limited to 60 total.
- Virtual mode applies changes from the overlay while running. Root mode reads the profile when the game starts; rebuild and update the native module to use the new limit. In root mode, NullFG still needs a positive output target for deficit measurement; choose a numeric Screen refresh rate.
- Validate on a real game surface using original, submitted and confirmed displayed FPS separately. The ceiling is a maximum, not a performance promise.
