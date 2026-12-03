# Instruments

[Undercut documentation](README.md) › Instruments

Play and design sounds with the Meridian sampler and the Vector Poly synthesizer.

## Meridian sampler

Choose **Add track → Meridian sampler track**. Its 16 pads respond to MIDI notes 36–51. Drop a WAV, AIFF or FLAC on a pad and edit the sample in the waveform. Drag the trim flags or enter exact start and end frames. Overlapping velocity zones alternate on successive hits. Open and closed hats can share a choke group. **Gate** makes note-off release a sound. **Chromatic** mode plays the selected source across the keyboard from its chosen root. Each pad has gain, pan, pitch, amplitude envelope and velocity controls. The standalone VST3 offers Main and three optional stereo auxiliary outputs, with a stereo fallback when auxiliary buses are disabled.

To sustain a sample while holding a key, enable **Gate** and choose **Loop** on the selected layer’s waveform. Set Loop In, Loop Out and a short crossfade in frames or milliseconds. Meridian cycles the selected region while the note is held, then plays into the rest of the sample on release. **Remove loop** is in the same panel.

In **Keyboard** setup, select **Mono legato** for overlapping notes on the same MIDI channel. **Chromatic glide time** controls how quickly the pitch slides to the newest held note. The sample keeps its position through the slide, including while it runs inside a sustain loop.

Right-click the instrument track and choose **Instrument outputs** to give supported mono or stereo auxiliary buses their own mixer strips. For Meridian, create a strip and assign pads to it in the same window. The source track holds the MIDI performance. Each output strip has its own inserts, fader, sends and group routing, and can supply a sidechain key. Use **Show source** from an output strip to return to its MIDI track. Freezing the source prints its active outputs so the individual mixer chains can still be edited. Thaw the source to activate an output that the freeze did not print.

Right-click a live audio clip and choose **Slice to Meridian**. The editor prints the audible comp, warp and clip-gain edits before the mixer. Choose transients, a musical division, or equal pieces. Double-click to add a boundary, drag to refine it, or use the frame field. Click a slice to audition. The editor shows the resulting pad and instrument track counts. **Create instrument** collects the source print, slice map and MIDI under **Sources/Sampler**. Multiple pad banks share a bus carrying the source strip’s mix settings. **Mute original clip** prevents a doubled performance. Undo restores the previous arrangement and keeps collected media available. A compressor processing overlapping clips can respond differently when those clips move to separate instruments. Downstream sidechains continue to listen to their selected source strip. Retained generated takes provide the same command under **Take actions**.

For a sound you want to play at different pitches, right-click the clip and choose **Create chromatic instrument**. Drag the waveform or enter exact In and Out times, then set a root note and fine tuning in cents. **Measure pitch** can identify a stable note in the selection. **Use measured tuning** applies its root and cent correction for you to review. **Create instrument** adds one playable Meridian track and collects the selected sample. The source clip stays in the arrangement. Play the new instrument from Meridian’s keyboard or arm it to play from MIDI.

Enter a **Preview note** and choose **Hear note** to listen at that pitch through Meridian before creating the instrument. Leave the field empty to hear the root. For a stable bass tone, choose **Find sustain loop** to locate a phase-matched join inside the trim. The highlighted cycle and its crossfade carry into the sampler. **Clear loop** restores one-shot playback.

Select up to 16 audio clips and right-click one of them to choose **Build pad kit from selected audio**. In Generate, shortlist the collected takes you want and choose **Take actions → Build pad kit from shortlist**. In the kit editor, change pad order, edit the name and source range for each pad, and listen before creating the kit. Undercut creates one empty Meridian MIDI track with the sounds assigned to notes 36–51 in order. It collects the selected samples and preserves the sources.

Large custom native kits use checksummed project-local pages under **Sources/Instruments/Meridian**. Repeated saves reuse the same audio pages. Full standalone VST3 presets and channel rack exports carry the playable samples. The project media desk can find missing original pages, and portable projects include the pages needed for recall. The custom PCM budget is 48 MiB per instrument. A slice conversion can distribute longer phrases across additional banks.

## Vector Poly

Vector Poly’s **Stack** voice adds a protected center saw, detuned side voices, adjustable starting phase, a separately centered sub, phase modulation and an oversampled nonlinear filter. **Stack / Aurora Ceiling**, **Stack / Rubber Relay**, **Stack / Slow Bloom** and **Stack / Folded Wire** supply four starting points. The original Classic voice and its stored patch indices remain available. New Vector tracks start with Aurora Ceiling. The four Club patches used in the earlier Long Division study also remain in the bank.

In **Stack Voice**, use **Sub direct** to blend the centered sine past the tone filter while keeping the voice’s envelope. **Sub octave** chooses one octave below the played note or the played pitch. A sweep of the saw’s filter can leave the sine floor steady.

Use **Tone low cut** to roll low frequencies off the Stack oscillators at 12 dB per octave before the main filter and drive. The centered sine keeps its own routing. Set **Sub direct** to 100% to hold the sine level through a filter sweep.

Use **Sub fade in** to give each new note’s centered sine a rise of up to 180 ms. The saw attack can speak while the sub swells in. Overlapping legato notes continue the current fade.

Use **Sub phase** to set where the centered sine starts on each new note. Try it against a repeated kick and root while leaving the MIDI timing in place. Overlapping legato notes continue their current cycle.

**Animate the saw inside each note.** Use **Saw spacing** in Stack Voice or the first oscillator of a Classic layer. It changes which upper harmonics reinforce as the two saw phases separate, while retaining the fundamental. **Envelope** applies the layer’s filter envelope to that spacing. Set Layer A and B independently or automate their spacing in the arrangement. The separate sub keeps its own pitch and shape.

Use **A** and **B** in Vector Poly's preset bar to compare two complete patch edits on the same MIDI part. The first switch to B copies your current patch. Edit B or load a factory preset there, then switch back to recall A. **A→B** or **B→A** replaces the other slot with the current sound. Both patches and the active slot are saved with the project and in Vector Poly's VST3 presets.

Use **Solo A** or **Solo B** to hear just the selected layer while you tune an oscillator, filter or bass-to-saw macro. Modulation from the other layer keeps running, and the shared delay's existing tails decay naturally. **Mono** folds the synth's stereo output after its delay so you can check what survives on a single speaker. These monitoring controls leave the patch and automation intact.

Click a macro name on Vector Poly's **Routing matrix** to label its job, such as **Saw lift**. The name appears in the matrix's source choices. A blank name restores the numbered label. A and B can hold different names, and presets carry the names. Host automation keeps the numbered parameter IDs.

Use **View** in the Routing matrix to show the routes driven by one macro. **Add destination** assigns a target to an unused routing row with depth at zero. Raise or lower the depth to bring the new movement in. Choose **All routes** to see the full matrix again.

Set **Source shape** on each bipolar route. **Positive half** uses the positive half of the modulation, **Negative half** uses the negative half, and **Rectified** folds both halves positive. For example, route Voice LFO 2 to cutoff with **Positive half** to open a low saw on one half of each cycle. Route the same LFO to pan with **Original** to keep the full stereo movement. Each route’s **Depth** sets how far and in which direction it moves.

Load **Bass / Low Ripple** and play in the low register. Raise **Open low saw** to bring out the detuned, tempo-shaped saw layer above its centered Stack voice. Counterweight - Low Ripple shapes the macro differently on strong and weak notes inside the original offbeat bass gates. Each oscillator also has its own automatable **Saw blend**, alongside waveform, tuning and stereo unison.

Route **Osc 2 level** or **Unison width** on either layer to blend in an oscillator or spread a unison stack while a note sounds. In Soft Relay, Macro 1 moves both destinations while a separate Ripple Saw lane adjusts the tone against an independent mono bass.

Use **Copy tone** and **Paste tone** to transfer shared oscillator, filter and envelope settings between layers, patches or A/B slots. The receiving layer keeps its level, performance routing, morph corners and engine-specific settings. The clipboard lasts while the editor is open.

Open **Noise** beside the monitor and tone controls to set the amount and color for each layer. Noise follows that layer’s filter and envelopes. Lower color settings sound darker and higher settings approach white noise. In **Service Entrance**, noise gives the Rail bass a little breath and supplies the filtered **Air on the stairs** part.

On Vector Poly’s **Modulation & delay** page, LFO 1 blends into a new clock division over 12 ms. You can move from eighth-note ripple to sixteenths during a held note while the filter follows the change.

In Vector’s **Matrix**, set **Voice LFO 2 phase** to choose where the cycle starts. **Note** starts a cycle for each note. **Grid** follows the transport when a musical division is selected. One-bar mode starts from the bar downbeat. The Voice LFO 2 routes and oscillator pulse-width modulation share that timing.

Set a macro’s **Response** in the Matrix to make its assigned movement arrive earlier or later in the gesture. **Linear** follows the knob directly. The response applies to all routes from that macro and retains their start and end values.

Choose a layer’s **Steep** filter setting to add two poles after its current filter. Each layer has its own setting. On **Empty Lift**, the second layer stays dark at the start of the Unfold gesture and opens into a wide saw.

Automate **Slope morph** on either layer to move toward the other filter slope. At 50%, the classic filter and Layer B pass through an 18 dB-per-octave low- or high-pass slope. Stack Layer A moves through 30 dB per octave. At 0%, the **Steep** selection sets the slope.

Use **Key track** to set how each filter follows the played MIDI note. At +100%, the cutoff moves one octave per keyboard octave relative to C4. Negative values reverse the direction. The setting follows the written note independently of pitch bend and oscillator tuning.

Use **Key width → Classic bass anchor** to bring the low partials of a detuned Classic voice back to a tuned center while its upper harmonics spread. Start with the held bass in mono and adjust the anchor through the sustain. Off recalls the previous Classic sound.

Use **Filter drive** to add saturation to either layer from 0 to 18 dB. It works with the filter envelope and cutoff as the patch opens. Filter bypass lifts the drive out of the signal path. Stack’s centered sine sub stays outside the added shaping.

In each layer’s filter ADSR, **Velocity → Depth** sets how strongly a strike changes the filter envelope depth. **Velocity → Decay** changes the decay time. Raise it to let a hard accent hold the saw open longer while quiet pickups close sooner.

Use **Detune curve** on Vector Stack to cluster the inner saw voices near the center or spread them toward the outer pair. Zero recalls the original spacing. The curve keeps the extreme offsets, center note, sub, and stereo pan positions in place.

Set **Wing fade in** on **Stack Voice** to let the six detuned saws grow after a note starts. The center saw and sub articulate immediately. Short pickups stay focused and held notes have time to spread. Change the time between notes to vary the attack across a phrase.

Set **Pitch drift** from 0 to 20 cents per layer to add slow independent variation to its voices. Use it on the wide saw and keys of Meter Room while the separate G floor stays on pitch.

Use **Scatter** in the Oscillator A or C header to vary where both oscillators on that layer begin when a new voice starts. Zero uses the fixed starts. The same performance recalls the same variations. Layer A’s Stack engine retains its own **Start phase**.

Load **Motion / Ripple Saw**, hold a bass note, and turn **Ripple Saw** on the **Stack voice** page. The rounded bass opens into detuned stereo saws while LFO 1 moves the filter at eighth-note intervals. Add **Ripple Saw** in the automation lane to write the transition. Change LFO 1's clock division on **Modulation & delay** to change the rate of the ripple.

Large steps on **Ripple Saw** open or close over 12 ms while a note is sounding. **LFO filter depth** uses the same transition time for its filter movement.

On **Modulation & delay**, turn LFO 1 **Contour** left for an earlier bite or right for a later swell within each subdivision. The note starts and LFO clock stay in place. At zero, Contour uses the original sine. Automate it on a held low saw to pull the filter accent toward or away from the kick.

**Fade in** in the **Voice LFO 2** section of the **Routing matrix** grows its modulation depth during each new note. The LFO keeps its Note or Grid anchor. A short pickup can keep its attack clear while the longer note develops more motion. Legato glide continues the existing fade, and zero starts at full depth.

In Vector’s **Performance → Slides**, set **Glide curve** to move early or late within the same glide time. **Legato retrigger** chooses which envelopes restart from their current level when a new note overlaps. Use **Filter** for a fresh cutoff attack over a continuous amp contour, and leave gaps between selected notes for harder attacks.

Open **Performance → Accents** for velocity-sensitive filter drive on either layer. Set **Threshold** just above the quiet pickups, then use **A drive** or **B drive** to bring the harder notes forward. **Decay** sets how quickly the added drive falls back toward the patch’s base drive. The amp and filter envelopes keep their settings.

**A cutoff** uses the same Threshold and Decay to open Layer A’s filter by up to 24 semitones on hard attacks. It also follows a new legato note while the existing envelope and glide continue. At zero, the cutoff accent is off.

Use **Performance → Dead notes** to assign a MIDI key to a short, unpitched strike. Place those strikes in the spaces between pitched notes. **Color**, **Decay**, and **Level** shape the attack, and note velocity still controls its weight. A dead stroke leaves the held pitch and glide intact. Turn it on for the patches where you want one key to trigger the strike.

Load **Motion / Ripple Wheel** to play the sweep from a MIDI mod wheel. **Ripple Wheel Depth** sets how much CC1 adds to the current **Ripple Saw** value, up to 100%. For example, a written value of 30% and a wheel depth of 50% reach 80% with the wheel fully open. Moving the wheel on a held note starts the filter and Stack transition from their current levels. Edit a recorded wheel gesture in the piano roll's CC1 lane. On MPE tracks, the manager channel moves its member voices together.

Load **Motion / Accent Wings** for a centered bass that adds a tuned fifth on harder notes. Move CC1 while holding the note to open the wide saw. On **Stack Voice**, **Blend** sets the written balance, and **Source** and **Depth** decide how much velocity or another performance control adds to it. You can draw Blend and Depth on separate automation lanes.

Open **Performance → Steps** to shape Vector Poly’s arpeggiator as an eight-step phrase. Turn on **Step pattern** and set **Accent**, **Gate**, or **Rest** on each step. Accent scales the incoming velocity, Gate scales the main gate setting within that step’s swung interval, and Rest leaves space while the note order advances. The step settings are automatable.

Right-click a clip on a built-in Vector Poly track and choose **Print Vector arpeggio to MIDI**. Undercut plays the source track through the selected span to capture the generated pitches, timing, gate lengths and velocities, including swing, step edits and latch. It opens the notes on a separate muted Vector track. The printed track uses the source timbre with the arpeggiator off, so you can edit the notes directly.

Open **Matrix** to assign **Macro 1–4** to any modulation row. Set a destination and depth for each assignment. Several rows can follow the same macro, whose knob can be played, mapped or automated. The **Bass to Saw** preset uses Macro 1 to open the filters and bring up a rhythmic stereo saw while the focused bass continues beneath it.

Load **Motion / Skyline Wings** for a harmonized saw. On **Stack voice**, choose **Octaves**, **Fifths**, or **Open Fifth** under **Wings**. Raise **Blend** to move the six stereo voices from detuned unison into the selected intervals while the center saw and sub keep the played note. Automate **Stack Harmony Mix** to bring the harmony forward during a held note or chord.

Load **Motion / Sync Arc** for a hard-sync sweep. Open **Modulation & delay → Hard sync**. **Mix** blends the original Osc B wave into a synced saw whose cycle resets to Osc A’s tuning. Hold a note and automate **Osc B Sync Pitch** to sweep through the harmonics while the reset pitch follows the note.

Choose **Pulse** on any of the four oscillators to reveal **Pulse %** and **PWM**. At 50% with zero PWM you hear the classic square. Move the width for a different harmonic balance, or use positive and negative PWM depths to move paired oscillators in opposite directions. Set the per-note Voice LFO 2 rate, waveform, or tempo division on the **Routing matrix** page.

Open **Project → Example projects → Production studies → Chromatic Transit - Morph and freeze**. The first track, *Dichroic keys*, opens Vector Poly's **Morph XY** page. Loop the middle four bars and watch the dot follow two written automation lanes. Drag across the pad to explore the four stored timbres. Each corner holds 36 continuous tone settings, including oscillator balance, detune, filter cutoff and envelope times. **Amount** blends the result with the base patch. The other Atlas sounds in the synth's program menu are *Arc light* and *Copper pulse*.

To design a corner, edit the base knobs, select A, B, C or D, and capture it on the Morph XY page. Double-click its name to rename it. **Go to** moves to that corner at full amount. To write a movement, bind **Timbre morph X** and **Timbre morph Y** to the instrument's automation lanes. The same parameters and corner data travel in the standalone VST3's state and exported VST presets.
