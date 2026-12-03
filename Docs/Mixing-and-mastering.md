# Mixing and mastering

[Undercut documentation](README.md) › Mixing and mastering

Balance and route channels, use the built-in devices, automate controls, and measure and deliver a master.

**On this page:** [The mixer](#the-mixer) · [Effect chains](#effect-chains) · [Groups, sends and returns](#groups-sends-and-returns) · [Built-in instruments and effects](#built-in-instruments-and-effects) · [Automating a plug-in control](#automating-a-plug-in-control) · [Sidechains, presets and reference listening](#sidechains-presets-and-reference-listening) · [Stereo imaging and the control room](#stereo-imaging-and-the-control-room) · [Repairing a ringing recording](#repairing-a-ringing-recording) · [Separating a lead from a pad](#separating-a-lead-from-a-pad) · [Mastering measurements](#mastering-measurements)

## The mixer

Each channel has a fader, stereo meters, pan, mute and solo. Drag the dot above a fader to pan. Double-click a pan or fader to reset it to center or unity gain. Shift-drag for fine changes, or double-click a gain readout to type a dB value. Select the **Master** strip to edit the stereo output chain.

**Trim several channels together.** Cmd/Ctrl-click strip names to select channels or Shift-click for a range. Drag a selected fader to move the selected channels by the same dB amount, or right-click the fader for an exact offset. Relative levels and written fader automation stay intact. The selected faders stop together when one reaches its limit.

**Audition a mixer selection.** Right-click a selected strip name and choose **Mute and solo** to mute, unmute, or solo the selection together. **Solo selection only** replaces the current solo set. Option/Alt-click **S** to do this from a selected strip, then Option/Alt-click again to clear the solos. One Undo restores the previous switch states.

**Route several channels together.** Stop playback and select the mixer strip names. Right-click a selected name and choose **Route selected outputs** to route them to Master or an available group in one Undo. If the channels already share a downstream destination, **New group for selected channels** inserts a unity-gain group in their path. Sends and sidechain keys retain their sources.

**Duplicate a track.** Right-click the track name in the arranger or mixer. **Duplicate track** adds a muted editable copy with its performance, devices, automation, and sends. **Duplicate track settings** creates an empty strip. Copies of MIDI instrument tracks include their auxiliary outputs. Duplicating a frozen track creates an editable copy from its underlying source. Hardware MIDI controller assignments stay on the original.

**Reorder tracks.** Stop playback and drag a track name in the arranger to the insertion line. Alternatively, choose **Move track up** or **Move track down** in the track menu, or move the strip left or right in the mixer. The track keeps its clips, routing, devices and automation. Undo restores the earlier order.

**Fold a group in the arranger.** Use the disclosure next to a group name or choose **Collapse group inputs** from its track menu. Routed inputs and nested groups fold together. Selecting a hidden track from elsewhere reveals its path. Folds save with the project and can be undone while playback continues.

**Find a track.** Choose **View → Find track** or press **Cmd/Ctrl+F**. Search by name, channel type or routed group. Use the arrow keys and Return to select it. Undercut reveals any folded groups on the way to the selected track and keeps the playback position and horizontal timeline view.

Right-click a pan control to open **Track pan** in the automation editor. Draw left and right positions over time, or enter an exact value such as **L 35%**, **Center**, or **R 60%**. The mixer shows the pan at the playhead while its curve is active. Click the automated control to return to the envelope. Pan runs before post-fader effects and sends. The **Counterweight – Stereo desk** portable study moves the Washers across the speakers over the original bass.

Mixer fader and pan drags audition under the pointer. Save keeps the committed mix, Escape restores it, and mouse-up commits one undoable edit. Linked faders move together.

Channel send level and balance also audition while you drag. Save keeps the committed send settings. Escape or closing the send editor restores them, and mouse-up commits one Undo step. Undo and Redo during playback keep the effects running as you restore fader, pan, or existing send settings.

In an automation lane, choose **Trim range** to raise or lower a whole passage while keeping the envelope shape. The form starts with the loop range. Shift+Option/Alt-drag in the lane to select another range, or enter its exact boundaries in the form. Use dB for volume and send levels, or percentage points for pan, send balance and continuous device parameters. One Undo restores the range edit.

With the automation lane focused, use **Cmd/Ctrl+C** to copy the selected range or the current loop. Move the playhead and use **Cmd/Ctrl+V** to repeat the curve on the same lane at the exact position. The lane background menu has both commands. Continuous curves, stepped values, and the envelope outside the pasted range are preserved. One Undo removes the paste.

In the Track pan automation menu, choose **Mirror pan in loop** to exchange left and right between the two loop markers. The envelope resumes its original direction at the right marker. The edit is undoable.

## Effect chains

Audio tracks, instrument tracks, groups, FX returns and the master each have two effect chains. **Add insert** places a device before the fader. **Add post FX** places it after the fader. Both accept the built-in processors and scanned VST3 effects. Drag the dotted grip on a device to reorder it or drop it in the other stage. The device keeps its settings, sidechain and automation when moved. Click the trash icon to remove the device, or use the three-dot menu for the same commands. Undo restores the last move or removal. Removing the instrument leaves the MIDI clips available and shows **Add instrument** in its place.

In a device’s Options menu or on a mixer effect row, choose **Copy effect to** and select the destination channel and stage. The copy appends to that chain with its settings, bypass, Settings A/B, sidechain and written automation. One Undo removes it. Hardware MIDI mappings stay on the original device.

To hear the selected mixer channels without their processing, use **Bypass channel effects**. Choose Inserts, Post FX, or both. Instruments, sends, and sidechain routing stay in place. One Undo restores each effect’s previous bypass state. During playback, bypassing an effect with zero processing latency and no routed sidechain keeps the other processors running. The same applies to Undo and Redo of that bypass.

Adding, copying, moving, or removing effects during playback keeps the existing processors running when their timing and routing can stay in place. For example, you can add Echo Delay after a latency-compensated limiter without cutting off a sounding return. Undo restores a removed effect with its captured settings and automation.

Right-click a mixer channel name or open **Project → Channel rack presets** and choose **Copy channel effects to**. This appends the source’s ordered inserts and post-fader effects to the matching stages on another channel. The destination keeps its instrument, effects, routing and automation. The copied devices carry the same settings and written automation, and one Undo removes the whole copy. Thaw either frozen channel before copying.

Open an effect’s three-dot menu and choose **Settings A/B → Store current settings as A**. Make an adjustment, then use **Swap A and current settings** to switch the device, or choose **Compare A on this channel** or **Compare A in the mix**. The listening comparison prints both states over the same loop with loudness matching. The device keeps its routing, sidechain and automation, and the stored A travels with the project.

Use **Save comparison** in the effect A/B window to keep both audio prints, the original settings digests, and the listening In/Out. Right-click **Compare** in the main window to reopen a saved effect comparison. A Working transfer includes the saved prints and their receipt.

Choose **Apply settings A** or **Apply settings B** in a named effect comparison to recall that capture on the original rack effect. The action is undoable and keeps the current channel routing, sidechain and automation. Newly saved comparisons carry both captured effect states in the Working transfer.

## Groups, sends and returns

**Group a drum kit.** In the mixer, select a drum channel and open its **Output** chooser. Create a group and point the other drum outputs to it. Insert a compressor on the group to process the entire kit together. Groups can feed other groups. The channel follows its chosen output once. Use the master strip for the final stereo chain.

**Share a reverb.** Open **Sends** on a source and create a Halo return, or create an empty return and choose your own effect. Set the amount in dB. **Pre** takes the signal after inserts and before pan, fader and volume automation. **Post** takes it after the fader and post effects. Choose **Automate level** to draw a reverb throw on the timeline. A send at silence can open on a single note. Audio, instrument, group and return channels can feed a return. The routing menus exclude choices that would create feedback.

**Add a shared send.** Select two or more mixer strip names, right-click a selected name, and choose **Add shared send**. Choose an existing return or create a fully wet ping-pong echo, swung echo, or ducked plate. Enter the starting level and choose a pre- or post-fader tap. The command adds the missing sends in one Undo and preserves the levels and automation already written for that return.

Each send has a separate **Balance** control after its pre- or post-fader tap. **Balance lane** opens an arrangement envelope for that one return feed. Enter **Center**, **L 35%** or **R 60%** for exact positions. Try the Cooling keys send in **Glass Kiln** to hear the short room follow its own envelope.

**Clear space around an attack.** Open **Sends → New FX return → Ducked plate return + send**. Halo's linked input detector lowers both channels of wet reverb while signal arrives. **Ducking** sets the maximum reduction and **Duck release** sets how quickly the tail comes forward again. On an insert, the detector still follows the direct input, while the Mix control keeps the direct path at its set level. The **Leave space for the breath** chapter in **Blind Corner** opens Ducking on the shared plate.

In Halo, **Late bass mono** keeps the low part of the reverb tail centered while higher reflections keep their width and orbit. It starts off. Dry sound, early reflections and the wet mono sum stay intact.

Halo’s **Early timing** offsets the early reflections by up to 24 ms in one speaker. Positive values delay the right side and negative values delay the left. The dry sound and late reverb keep their timing. At zero, both speakers use the original early-reflection timing.

**Throw a sound across the mix.** Open **Sends → New FX return → Ping-pong echo return + send** on a source channel. The stereo return starts with fully wet quarter-note repeats and an enabled post-fader send at −12 dB. Set **Division** for straight, dotted or triplet timing, adjust **Width**, and draw the send level across the phrase. The **Dub reply between phrases** chapter in **Heat Mirage - Club Mix** demonstrates dotted-eighth throws on percussion.

**Swing the repeats.** Choose **Swung ping-pong echo return + send** for fully wet eighth-note Pocket Swing. With **Tempo sync** and **Ping-pong** on, **Swing** sends the first repeat early to the left and delays the next interval to the right. Together the intervals span two divisions. At 50% they are equal. **Dual clock** uses its own left and right divisions. Try the separate **Pocket Swing** VST3 preset on an insert with 30% Mix.

Set **Feedback decay** to fade the ordinary repeats by 60 dB over a musical duration of 1 to 16 beats. With unequal delay times, Echo adjusts the gain for the time until the next repeat. The first throw keeps its level and Hold uses its own settings. With **Feedback decay** Off, the normal Feedback knob sets gain per repeat. Echo uses the last valid host tempo, starting at 120 BPM.

Use **Feedback high-pass** to take bass out of the regenerating repeats. The first echo keeps its body and the later repeats leave space for the kick. The feedback cut starts off.

Use **Key low-pass** to focus Echo’s Input or External ducking detector on the kick when the key contains a full drum mix.

Use **Stereo feed** to let side detail from a wide source into both ping-pong delay lines. A centered source still starts on the selected speaker. At 0%, the delay uses the input center alone.

**Move the space around the repeats.** In Echo Delay, raise **Diffusion** and use **Diffusion motion** to swing the soft reflected sound from side to side. **Motion period** chooses a quarter note, half note, one bar, or two bars. Negative depth swaps the left and right motion. The direct repeat timing and mono sum stay intact. Once the 24 ms fade to Off finishes, reopening restarts the sweep from the same phase in playback and bounce.

Use **Hold** in Echo Delay after a throw to recirculate the captured repeats. Hold fades new input out of the loop. **Mix** and **Width** stay available. Release Hold to return to the normal feedback setting. The **Service Entrance – Hold and Grid** study uses a step envelope to sustain an alternating latch echo through the break.

**Write a throw from clips.** Select one or more clips and choose **Write send throw** from their context menu. Choose an existing return or create a straight or swung ping-pong echo or Halo room. Set the send level for the last sixteenth, eighth or quarter note, or for the entire selected clip. Each source writes its own envelope. Overlapping windows join, short ramps smooth the edges, and the previous send curve carries on around each window. A new send starts from silence. Echo and reverb tails continue after the input closes. Undo removes the edit in one step.

In the throw dialog, choose **Alternate left, then right** or **Alternate right, then left** to write the balance envelope alongside the level. Set **Balance depth** to control how far each throw moves. Each source alternates in timeline order, with overlapping clips counted as one throw. **Offset echo** in the Stereo Moves study lets you hear those alternating feeds across independent 103 and 171 ms delays.

In the piano roll, select the notes you want to echo and choose **FX throw**. Use **Entire note** for a short stab or choose the last sixteenth, eighth, or quarter note to catch the end of a sustained bass note. The editor writes the track send over those time windows, including any other notes sounding at the same time. The return rings after the send closes.

The channel path runs from source through inserts, fader/pan and post effects to the selected output. The master runs the summed inputs through its inserts, fader and post effects. A limiter in master Post FX therefore catches peaks after master gain changes.

## Built-in instruments and effects

| Device | Controls and purpose |
| --- | --- |
| Meridian | A 16-pad polyphonic sampler with velocity layers, round robin, chromatic playing, nondestructive waveform trim, choke groups, per-pad envelopes and optional auxiliary outputs. Three original kits are included. |
| Vector Poly | Two independently balanced layers, four oscillators, up to eight stereo unison lanes per oscillator and 16-note polyphony. Each layer has its own resonant filter and envelopes. **Stereo key tracking** narrows notes below the **Width pivot** while upper notes use the patch's full stereo width. Includes pulse-width modulation, oscillator hard sync, a host-tempo arpeggiator, mono/legato glide, performance modulation, stereo delay, Smooth/Extended oscillator response and 43 factory patches. Its global and per-voice LFOs also offer tempo-synced straight, dotted, triplet and one-bar divisions. The eight-row mod matrix connects performance controls, envelopes and LFOs to either layer with bipolar depth. Try **Bass / Low Ripple**, **Motion / Ripple Saw** or **Motion / Accent Wings**. |
| Tide Rider | Stereo-linked level riding with a K-weighted detector, independently bounded boost and cut, response, gating, pause hold and output trim. Capture the current active input as a fixed target or follow a music-bed sidechain at a relative LU offset. Six factory programs include a unity metering setup. |
| Parallax | Four-band stereo imager with adjustable crossovers, signed width, pan, generated stereo, side recovery, per-band solo and bypass. The vectorscope and phase correlation show how the image changes. Eight factory programs include mono-source treatments and bass recovery. |
| Halo Reverb | Stereo room, plate and hall programs, independently tunable low/mid/high decay, early/late balance, pre-delay, diffusion, modulation and stereo width. **Early width** sets the reflection spread before **Early reflection pan** positions it. **Late width** controls the stereo spread of the tail. **Late orbit** moves that tail on the host beat grid with an adjustable phase. **Duck source** chooses the input or an external key. Set **Duck target** to **Late tail** to keep the first reflections audible while the key controls the decay. **Ducked plate** is included alongside the eight factory programs. |
| Echo Delay | Free-time or host-synced stereo delay with ping-pong, feedback filters, ducking, width and mix. **First repeat side** picks the opening speaker. **Dual clock** sets separate left and right note divisions or millisecond times. **Feedback balance** leans recirculating repeats to either side. **Feedback low-pass** darkens successive repeats while the first throw retains its tone. **Tone spread** changes the relative brightness of the wet sides. **Diffusion** adds short reflections. **Bass mono** centers the lower wet signal. **Duck source** accepts an external key. |
| Orbit Chorus | Three modulated delay taps with depth, delay time, stereo spread, wet low cut, tone and mix. **Stereo phase offset** shifts the right wet sweep, and **Wet width** scales the stereo side content. **Wet width low anchor** preserves the original width of the lower wet signal. **Half-note sway** uses opposite stereo motion at full spread. |
| Sweep Flanger | Short modulated comb delay with signed feedback, polarity, stereo spread and an offset for the right wet sweep. **Stereo cross-feedback** determines how much of the delayed signal returns through the opposite channel. **Wet low cut** rolls off the bottom of the audible effect. **Quarter relay** uses the host quarter note and opposite stereo motion at full spread. |
| Pendulum Pan | Tempo-synced or free stereo panning with wave shape, depth, center, phase offset and output trim. **Swing** extends the first half of each cycle and shortens the second by the same amount. **Keep source width** moves the Mid signal while retaining the source's Side contribution. Use it with **Low anchor** to pan the upper part of a wide bass and keep the floor steady. The pan preserves the mono sum at unity trim. Try **Anchored sway** on layered bass or **Quarter sway** for percussion. |
| Grain Crusher | Independent bit depth and sample-hold rate with drive, input smoothing, wet tone and parallel blend. **Low protect** keeps the dry bass under the crushed upper sound by filtering the difference that Grain adds. Four factory presets cover lightly textured edges and stronger digital coloration. |
| Alloy Saturator | 4× or 16× FIR-oversampled saturation with drive, asymmetry, high tone, drive compensation, latency-aligned parallel mix, and output trim. **Drive envelope source** selects Stereo peak, Mid or Side as the signal that drives the envelope. **Color placement** independently directs the saturation change to Stereo, Mid or Side. **Drive focus** shifts how hard the upper frequencies hit the saturation. Use **Bass protect** and **Color high cut** to set the lower and upper edges of the added saturation. **Voicing** offers Original, Rounded and Valve. |
| Spectral EQ | 24 draggable bands, static or keyed dynamics, stereo and mid/side placement, pre/post/key spectrum overlays, frequency picking and gain-difference audition. Broadband dynamics in minimum phase provide zero-latency processing. Per-frequency dynamics can act on individual partials in a bell or shelf, using an internal or external signal. Static minimum-phase or linear-phase EQ can follow that stage. |
| Prism Multiband | Four phase-compensated bands with downward/upward compression and expansion, adjustable range, per-band external key routing, solo/mute, an upward gain cap, parallel mix and eight named programs. Choose Stereo linked, Mid or Side for each band with **Stereo field**. |
| Ember Synth | 24-voice subtractive instrument with pedal, pitch bend, wheel and pressure expression, band-limited high-register oscillators, smoothed cutoff and level, and six playable patches. |
| Drift Pad | 24-voice stereo pad with spread, evolving harmonics, channel and poly pressure, band-limited oscillators, separate performance presets and a legacy Original patch. |
| Contour EQ | Low shelf, mid bell and high shelf with continuous coefficient transitions, sample-positioned output trim and five factory programs. |
| Press Compressor | Stereo dynamics with adjustable knee, internal or external detector, gain-reduction metering, parallel mix and five factory programs. **Max reduction** caps how far the compressor can pull down the wet signal before Makeup and Mix. **Key high-pass** and **Key low-pass** shape the detector’s frequency range. **Stereo link** blends independent left and right gain reduction with the shared detector gain. **Linked detector** chooses L/R max, L/R power, Mid, or Side for that shared gain. **RMS** uses a 20 ms power average. **RMS glue** is available as a separate VST3 preset. |
| Crest Transient | Zero-latency attack and body shaping with parallel mix, output trim and a live gain display. **Timing** scales the attack and body response from 25% to 250%. **Stereo link** blends independent channel shaping with the shared detector response. **Detector high-pass** controls what the envelope follows. **Shape low cut** controls which frequencies the attack and body knobs reshape. Use it to keep the sub steady while bringing forward the upper attack. Try **Percussion Focus**, **Soft Front**, or **Tight Kick**. |
| Pulse Duck | Stereo-linked rhythmic gain shaping from the host grid or a sidechain transient. Set depth, attack, hold, recovery and recovery shape. **Duck below** sets a crossover for low-band gain reduction. **Key lockout** sets how soon a sidechain transient can trigger again. Use it to keep a kick reflection from restarting the bass envelope. The grid follows musical divisions through the host meter and accounts for changes in the clock during tempo ramps. Try **Quarter Pump**, **Offbeat Pocket**, or **Kick Room**. |
| Beacon Limiter | Sample Peak and 8× True Peak modes, stereo linking, lookahead, hold, release, safety margin and a separate reconstructed output meter. In True Peak’s **Adaptive** mode, **Transient recovery** sets how fast the limiter eases off after an isolated peak, and **Sustain recovery** controls the response under sustained gain reduction. **Difference** plays the signal removed by limiting at a padded level. |

On Parallax’s Low-band panel, **Bass side guard** reduces the lowest band’s Side signal when it dominates the Mid. The center bass and upper bands keep their processing. At zero, the guard is off.

In Orbit Chorus, **Wet duck** pulls the chorus back by up to 18 dB on strong hits. Both wet channels get the same gain. **Duck release** sets how quickly the spread returns after the hit. The dry signal follows the Mix setting, and zero Wet duck preserves the original chorus.

In **Beacon Limiter**, play the passage you want to check and choose **Measure**. After three seconds, switch between **Input** and **Limited** at matched listening levels. Both views share a live headroom pad when the music gets louder. Beacon shows the current reduction. Choose **Output** before a real-time bounce.

In Beacon’s **True Peak** mode, set **Release sync** to let the base release follow a note division at the current tempo. Sixteenth-note release at 128 BPM is about 117 ms. Adaptive recovery can still respond to the material. With sync Off or tempo unavailable, Beacon uses the Release time in milliseconds.

In **Adaptive** release mode, raise **Bass recovery** to ease out of gain reduction more slowly on bass-heavy material. It starts off. The true-peak ceiling and lookahead continue to use their existing settings.

In **Echo Delay**, turn on **Hold** after a stereo throw to keep the repeats while isolating the delay from the next input. Choose **Hold decay → Sustain** to keep the held loop, or choose a beat length for a 60 dB fade. Different left and right delay times follow the same elapsed decay. Automate Hold to catch a throw at a transition and let the repeats clear in time for the next section.

In **Alloy Saturator**, choose **16×** under **Oversampling** to reduce aliasing on heavily driven tones. **4×** keeps the original processing. Both rates use the same compensated latency. The 16× setting uses more CPU.

Use Alloy’s **Drive low cut** to filter bass out of the signal feeding the drive. The clean low end rejoins the driven signal before tone and mix. **Bass protect** can then control how much low-frequency color the drive adds. The new cut starts off. After a filter fades to Off, the next automated change starts at its new cutoff. This applies to Drive low cut, Color high cut, and Bass protect.

Turn on **Phase Lock** in Orbit Chorus or Sweep Flanger and choose a musical division to anchor the sweep to the host’s musical position. Replaying the same beat after a seek or loop brings back the modulation phase. The one-bar setting follows the host’s meter and bar start. While stopped or when the host has no musical position, modulation runs freely.

Orbit Chorus, Sweep Flanger, Grain Crusher, and Halo Reverb use a short crossfade for plug-in bypass. VST3 hosts that keep sending audio during bypass let the effect’s clock and history continue, so it can return on time when you re-enable it.

Choose **Pre-delay sync** in Halo Reverb to time the space before the wet onset. A dotted thirty-second note gives 85.2 ms at 132 BPM. Halo follows host tempo and blends between delay taps on tempo changes. **Free** and hosts without valid tempo use the manual millisecond knob.

All twenty devices are available inside the app and as separate VST3 bundles for compatible hosts. Find Echo Delay, Orbit Chorus, Sweep Flanger and Pendulum Pan under **Delay and modulation**. Halo, Grain Crusher, Alloy Saturator, Crest Transient and Pulse Duck are available directly in the effects menu. Orbit and Sweep’s tempo presets are available in their editors and in the `.vstpreset` bank. Their VST3 host Program selectors keep four automation positions for older sessions. For third-party devices, open the sliders menu and choose **Scan installed VST3 plug-ins** or **Scan a plug-in folder**. Discovered effects appear under **Add insert** and **Add post FX** and instrument plug-ins appear under **Change instrument**. Projects store plug-in settings. A project moved to another computer needs the matching third-party plug-ins installed and scanned there.

## Automating a plug-in control

Open an instrument or effect editor, click **Learn control**, then turn the knob you want to automate. Undercut opens the corresponding timeline lane at the playhead. Alternatively, choose **Automate** on the device in the rack and search for a parameter by name or group. A device with existing bindings shows its lane count. The same controls are available on master-bus devices.

- **Draw an envelope.** Click the lane to add points and drag to change timing and value. The readout uses the plug-in's units. Shift-drag adjusts the value more finely. Option/Alt-drag allows free timing. The move is audible while you drag, and mouse-up commits it in one Undo step. Escape discards the move. A mid-drag save uses the committed curve and device settings. Right-click a point or select it and press Delete to remove it.
- **Draw a ramp.** Click **Ramp**, choose **Linear**, **Ease in**, **Ease out** or **S-curve**, then drag between two points on a continuous lane. Hold Option/Alt for free timing. The original envelope resumes at the right edge. Press Escape to cancel the drag or leave Ramp mode.
- **Record a move.** Arm **Write moves** in the plug-in editor and move a control during playback. With transport stopped, a move writes at the current playhead. Disarm **Write moves** when finished. Undo restores the previous curve.
- **Audition a change.** Toggle **Read** on the lane to suspend or resume its automation. Use the target picker to switch between mapped parameters and track volume, add another parameter, or remove a lane.

**Shape a transition.** Select a breakpoint and use the curve chooser to set Linear, Hold, Ease in, Ease out, S-curve or Bézier. The first point of each segment owns its outgoing shape. Drag the two diamond handles to bend a Bézier segment, or Cmd/Ctrl-drag the line. Inserting a point on the curve subdivides it. Double-click a point or press Enter to type its exact project-beat position and native value, including dB, filter frequency or a named switch setting. Track volume and sends are evaluated per sample. VST control curves use 32-sample updates with events at exact breakpoints.

**Resize an automation phrase.** Copy the automation from the selected range or loop. Select a destination or set Loop In and Out, then choose **Fit copied automation to range** in the lane menu or press **Cmd/Ctrl+Shift+V**. Bézier shapes and stepped changes keep their relative timing. The existing curve resumes at the destination’s right edge.

**Write a mix move.** Choose **Touch** or **Latch** in the device editor and arm **Write moves**. Touch returns to the existing envelope when you release a control. Latch keeps each moved control at its last value until the pass ends. Stop, seek, loop wrap, disarm or close the device to finish the pass. The pass is one undoable edit. The stopped playhead still supports writing an individual point.

**Map a hardware controller.** Choose a parameter in the device editor and click **Learn CC**, then move the controller. Its MIDI channel and CC number appear beside the target. Match or cross the parameter's current value to pick it up. The assignment moves with the device and is saved in the project. Use **Unmap** to release it. A mapped incoming CC operates the host control. Other live messages and authored clip events continue to the instrument. Arm **Write moves** to print knob movements as an automation envelope.

Each binding belongs to one instance of one plug-in. Moving that instance between Inserts and Post FX carries its automation with it. Envelopes play back in the arrangement, in stereo mixdowns and in the appropriate channel stems. The demo's Glass keys track contains a seven-point filter cutoff envelope for Vector Poly.

## Sidechains, presets and reference listening

On a bass channel or group, open **Add insert → Keyed Kick Room insert** and select the kick track. Undercut adds Pulse Duck with that dry sidechain, 6.8 dB of depth, and **Duck below** set to 145 Hz. The editor opens so you can tune the crossover and recovery to the groove.

When the key is a mixed drum bus, use Pulse Duck’s **Key low cut** and **Key high cut** to focus the detector on the kick. Try a 30–150 Hz key band, then adjust **Duck below** to decide which part of the bass to reduce. The key filters have 12 dB/octave slopes and start off.

Raise **Key dynamics** in Sidechain mode to make softer drum hits pull less gain. Pulse measures the key peak during Attack and holds that depth through the hit. At 0%, every accepted hit uses the same depth.

A device with a sidechain input has a **Key** control in its rack row. Choose the source track there or in **Device options → Sidechain source**. The source is tapped after its audio or instrument and before its inserts, pan, fader and mute. This lets a muted guide trigger compression. Source tracks can appear anywhere in the arrangement. In Prism, **Ext key** selects the external trigger for each band; Spectral exposes the detector per dynamic band. The bass in the demo is keyed from Kick & snare. Isolated stems retain the key signal for detection and exclude it from the destination audio.

In Echo or Halo, select **External** under **Duck source**, then choose the key on the return’s rack row. Use the duck depth and release to shape how far the wet signal dips and how quickly it comes back. The key’s audio stays on its own track.

Echo’s **Duck attack** controls how quickly the wet signal dips after a key hit. Halo’s **Detector high-pass** reduces low-frequency influence on wet ducking. Both controls work with either the main input or the external key.

Open **Presets** in a device editor to save and load standard `.vstpreset` files. Each new save gets a fresh file. Undercut’s built-ins share the external VST3 class IDs, so the same preset can travel between the native rack and another VST3 host. A preset for a different device is rejected before recall. The default personal library is **Music/Undercut/Presets**. The release also includes the factory bank as individual preset files.

Choose **Compare** for a local reference audition. Load two finished mono or stereo renders, allow analysis to finish, and switch between them at the shared playhead. The desk compensates their integrated loudness over the common duration and leaves headroom for reconstructed peaks and sample-rate conversion. **Start blind trial** hides the mapping. Audition both slots, record a preference and reveal the sources. **Save trial** writes the measurements, mapping, section and actual listening times only when you choose. Under **Generate → Take actions**, you can compare a generated take against another version, including a previously rejected take.

The speaker button beside **Loop** changes the shared Control Room mode for both sides of a comparison. Check the same position in Stereo, Mono, or Side without restarting playback. A saved blind-trial receipt includes the speaker mode and Dim setting at the time of the choice.

Use **Match A to B** in Compare to measure the selected common span and save a tonal-match preset for Spectral EQ. It measures relative tone after accounting for level, fits broad and bounded EQ adjustments, and shows the estimated change. Load the saved `.vstpreset` on your track or master and edit the bands there.

**Hear the difference.** With exports that share a time origin, choose **Listen A−B** to hear the level-matched difference at the same playhead. The meter holds its sample peak before monitor trim. Playback uses 6 dB of safety attenuation. Starting a blind trial clears and hides the difference control.

Echo Delay fades in and out of host bypass over 12 ms while its stereo delay and sidechain continue running.

## Stereo imaging and the control room

Open **Project → Example projects → Production studies → Chromatic Transit - Platform edit** and play the loop. *Split rail bass* changes polarity between its two channels in the middle four bars. *Platform bell* begins as a mono recording. The project folder contains the original stereo version, a version with the bass narrowed, and the version with its low notes recovered.

**Shape the mix.** Open Parallax as an insert or post effect. Drag a band's width or a crossover, or select the band to enter a value. At 100% width the original stereo relationship is preserved. At 0% the band folds to its mid signal. Negative width reverses the side signal. **Generate** derives a new side component from the band's mid to give mono material stereo width. The opposing additions cancel when summed to mono. **Recover** can put some of the original side into the mid when narrowing. At mono width, +100% recovers the band's original left signal and −100% its original right. Parallax reports 2,048 samples of processing delay at 48 kHz (42.7 ms), which Undercut compensates in the mix. Listen to the result before raising the output trim. Side, Generated and Difference audition in Parallax are plug-in parameters and can print in a bounce. Return the plug-in to Program for the full image.

**Check the speakers.** Click **Monitors** in Undercut's footer or open **Settings → Control room**. Stereo plays the original output. Mono sends `(L + R) / 2` to both speakers. Side plays the difference with opposite polarity in the two speakers. Left and Right each send one channel to both speakers. Swap exchanges the speakers, and Dim attenuates hardware output by 18 dB. The footer shows an active listening mode even after closing the control room. Right-click it for quick switching. Monitor choices apply to local playback and file auditions. Exports, freeze files and recorded sources keep their original channels.

**Check bass translation.** Choose **Listening band** in the Control Room or the Reference speaker menu. **Sub** passes 35 to 120 Hz, **Bass body** passes 120 to 900 Hz, and **Small speaker** passes 180 to 6500 Hz. Combine any of them with **Mono** or **Side**. The filtered modes leave 8 dB of monitor headroom and **Full range** restores the normal playback path. Program meters and the full-range Reference loudness match keep measuring the unfiltered signal. A blind trial receipt records the band selected at the time of the choice.

**Find a mono problem in a bounce.** Choose **Export → Analyze an audio file**. For a stereo file, the report compares mean stereo energy with the energy of the mono fold. The report measures the full range and the region below 120 Hz independently. It flags adjacent 100 ms windows with at least 6 dB loss and stereo RMS above −60 dBFS. The chooser retains the 16 passages with the greatest mean loss. Select one, press **Listen**, and use **Loop** to repeat the short section while checking it. Open **Monitors** to check that passage in stereo or mono. Times are relative to the encoded file.

## Repairing a ringing recording

Open **Project → Example projects → Production studies → Porcelain Room - Spectral repair**. Undercut opens Spectral EQ on a recording of porcelain mallets. The locally synthesized performance contains a resonant enclosure and a softer, pitched rim. The session uses generated cover artwork. The main mix treats the ring. The same folder contains the untreated, broadband, clean-reference and external-key versions, with the original recordings retained under **Sources**.

In the Dynamics panel, choose **Per frequency** to enable the frequency engine and process individual partials within the band's bell or shelf. **Range** sets how far those partials can move, and **Selectivity** controls how narrowly the response follows them. **Absolute** uses the measured level at each frequency. **Relative** also takes account of how far a partial rises above its neighbors. Use **External** to drive those changes from another track’s spectrum. The measured gain trace shows the movement of the selected band over frequency. **Difference** auditions the complete wet-minus-dry signal.

At 48 kHz the frequency engine adds 2,560 samples (53.33 ms). Keeping the engine on holds that latency when its spectral bands are idle. **Settings → Delay compensation** shows the actual live path to the master, alignment added to other tracks, device-reported processing times, sidechain waits and the current audio buffer. Select a channel and open a device from the report. **Save report** writes a separate JSON file inside the project’s **Reports** folder. To inspect the offline graph at the project’s render rate, use `--latency-report <session> --output <new.json>`. External sessions can also specify `--vst-folder`.

## Separating a lead from a pad

Open **Project → Example projects → Production studies → Glass Current - Lead pocket**. Spectral EQ opens on the Lantern pad with the Reed lead as its external key. Band 9 ducks a shared partial near 441 Hz. Its range has an automation lane, so the cut can deepen through the middle section and ease back for the ending.

1. To set this up in another song, add Spectral EQ to the track you want to make space in. Use **Key** in the device window to choose the competing track. Start playback and enable **Input** and **Key** to compare the two spectra. **Output** shows the processed track.
2. Use **Freeze** to hold the measured frame. **Find peaks → Duck shared tones** creates a bell on an available band, switches its detector to External and sets a starting threshold from the measured key level. You can also add a static bell from a peak in any input. **Graph labels** identifies individual measured frequencies. Option/Alt-double-click a marked point to use it.
3. Choose **Band**, **Detector** or **Difference** in the Listen menu to hear the selected region, the dynamics key or the wet-minus-dry signal. Return to **Mix** for the whole output. Closing the editor ends audition. Bounces use the programmed EQ.
4. Double-click empty graph space to add a band. Drag a box around several nodes to select them, then drag them together or scroll to change Q. Right-click for band actions. The page selector reaches all 24 slots. Choose ±3 or ±6 dB to make fine mastering adjustments. The selected band, graph scale, spectrum channel, visible traces and editor size save with the project.

## Mastering measurements

Select the master strip to inspect program loudness and held true peak. Momentary and short-term use 400 ms and 3 s windows. Integrated loudness uses absolute and relative gates. The meter also tracks loudness range and held maxima. Reset starts a new measurement. Metering samples the master before the metronome.

Use **Export → Analyze an audio file** to measure the final encoded file. The report includes channel layout, sample rate, frame count, duration, sample peak, reconstructed true peak and program loudness. Supported declared surround layouts have per-channel peaks and speaker-weighted loudness. For an unlabeled multichannel WAV you must know and explicitly choose the speaker order. **Measure after stereo mixdown** opens a report after a successful bounce. **Save report** preserves it beside the audio with a new filename.

Open **Codec preview** in Render Analysis to encode a local Vorbis listening copy at 128, 192, or 320 kbps VBR quality. Undercut measures the decoded file with 32× true-peak reconstruction. Open the result in **Compare** for level-matched A/B or the difference signal. This uses Undercut’s included encoder.

**Find the peaks.** The file analysis flags true-peak passages above −1 dBTP and counts full-scale samples. Select a peak or click its amber marker, then use **Listen** or **Loop** to hear the surrounding audio. Saved reports include the measured value, channel and file time.

Use **Export → Song loudness-targeted master** or its Loop equivalent to enter an integrated LUFS target and true-peak ceiling. Undercut renders the existing master chain once at float precision. At the default **Max Beacon peak reduction** of 0 dB, Undercut uses one gain for the whole file. Allow up to 6 dB of stereo-linked peak reduction if the ceiling prevents the master reaching the target. Beacon runs after the existing master chain, with its lookahead removed from the delivered file. Delivery uses a wider 32× offline reconstruction when choosing gain and verifying the decoded WAV. The result shows actual peak reduction, applied gain and delivered levels. The ceiling and reduction cap can leave the delivery below target. TPDF dither is available for 16- and 24-bit PCM. The file retains its duration and section cues.

Choose **Audition** in Master delivery to hear the actual encoded target in Reference A/B against the captured master at matched playback loudness. **Adjust target** tries another target, ceiling or reduction cap using the same captured performance. **Save this WAV** publishes the bytes heard in B to **Mixdowns** with the original format and cues. Start a new audition after editing the mix.

Use **Export → Song master variants** or **Loop master variants** to deliver several WAVs from one source render. Edit each file name, loudness target, peak ceiling, maximum peak reduction, bit depth and dither. All files share the export sample rate, frame range and section cues. Undercut verifies the encoded WAVs and saves them in a new **Mixdowns** folder with **Master variants.json**, which lists delivered levels, applied gain, peak reduction and any peak-constrained target.

Use **Export → Compare loop mastering** or **Compare song mastering** to hear the pre-master and final master at matched loudness. Undercut captures both stereo signals from one performance, aligns their samples using the processing latency, and opens them in the reference player. The pre-master is the master input at unity. The master includes both effect stages and the master fader.
