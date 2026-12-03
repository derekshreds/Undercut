# Generating audio

[Undercut documentation](README.md) › Generating audio

Generation is optional. It uses your own Google AI Studio or Stability AI key, and everything else in Undercut works without one.

**On this page:** [Setting up](#setting-up) · [Bringing takes into the arrangement](#bringing-takes-into-the-arrangement) · [Variations from your own audio](#variations-from-your-own-audio) · [Instrument parts and samples](#instrument-parts-and-samples) · [Full songs with Lyria](#full-songs-with-lyria) · [Reviewing and comparing takes](#reviewing-and-comparing-takes) · [Drafts and search](#drafts-and-search) · [Guiding a generation](#guiding-a-generation) · [Fitting section cues](#fitting-section-cues)

## Setting up

Open **Generate**, choose the workflow, and paste the corresponding Stability AI or Google AI Studio API key into the masked field. **Remember key** stores credentials separately for each provider. **Use saved key** retrieves the selected provider’s saved key when you click it. The backed stores are macOS Keychain, Windows Credential Manager, and Linux Secret Service on builds with libsecret and an available desktop keyring. If the key is in a separate app’s credential store, enter it once in Undercut. Existing takes, audition and timeline placement work without a key. Generation runs in the background. Both providers meter usage. [Stability AI developer platform](https://platform.stability.ai/) · [Google AI Studio API keys](https://aistudio.google.com/app/apikey)

## Bringing takes into the arrangement

**Bring in audio made elsewhere.** Click **Import audio** in Generate or drop a WAV or MP3 on the take list. Undercut keeps the original file bytes and labels the take **Imported audio**. Import works locally with a mono or stereo file up to 192 MiB.

Select an audio or MIDI clip and click **Fit to clip** to open a review at its span. With no clip selected, **Review fit** starts at the loop. Choose the source In and Out, adjust pitch and clip level, and add beat anchors where a note or transient needs to line up. **Compare in mix** auditions the fit through your chosen track. **Place B on new track** or **Place B on track** commits the version you heard. Use **Part A/B → Save fit draft** to return to the setup later, or right-click the fitted clip and choose **Review fitted part** to revise it. Working projects carry the original audio and saved fit drafts. A `.undercuttake` export carries the original audio into another project.

**Put a take in the arrangement.** Set the playhead, select the take in **Generate**, and click **Add to timeline**. Undercut creates an audio track and selects the clip in the arrangement. To use an existing audio track, select its track header, then choose **Generate → Take actions → Add to selected audio track**. Leave enough room after the playhead for the audio. To comp it into a clip that's already there, select that clip and use **Take actions → Add as take on selected clip**.

**Layer saved parts.** Drop several WAV, MP3, or portable take files into Generate to collect them. Select the takes with Command-click on macOS or Control-click on Windows, or use Shift-click for a range. Set the playhead and choose **Layer takes**. Each original starts there on its own editable audio track. One Undo removes the complete placement.

**Place just the passage you heard.** In **Generate → Take actions**, choose **Trim and place at original speed**. Drag the waveform boundaries or enter Source In and Out, then audition the excerpt. Choose an existing audio track or a new one. The editor starts at the captured playhead position, and you can enter a different start in bars, beats and ticks. **Place excerpt** keeps the original sample timing and selects the new clip. The saved take stays intact and one Undo removes the clip.

Choose **Compare in mix** in the same editor to hear the current mix as A and the planned clip through its chosen channel as B. The comparison includes the neighboring beats. **Place excerpt from B** applies the exact source range, speed, timing and destination from the audition. Changing the trim, destination or arrangement asks you to compare again.

**Reuse a take in another project.** In **Generate → Take actions → Portable take**, choose **Export portable take** to save a `.undercuttake`. In the receiving project, drop the file onto Generate or choose **Import portable take**. The saved audio, brief text, cue names and cue times travel together. For a transferred Stable Audio instrument part, choose **Fit part** to review the source against the selected audio or MIDI clip or the loop in the receiving project. Project-specific section links, source references and request logs stay with the originating project. A repeated import selects the existing copy and keeps its local shortlist mark.

## Variations from your own audio

**Draft a variation from audio.** Right-click a clip and choose **Draft Stable Audio variation**, or choose **Audio reference → Prepare track loop** in Generate. Undercut captures the selected audio with its comp, warp and clip gain before the track mixer. Use a passage from 6 seconds to about 70 seconds for the collected stereo WAV. The reference menu lets you audition the saved WAV, set **Variation amount**, or remove it. **Drafts → Inspect request** shows the audio-to-audio route and its payload fingerprint. **Generate variation** sends the displayed reference and your brief to Stability AI. Saved drafts and Working project archives carry the collected WAV. [Stability audio-to-audio documentation](https://docs.stability.ai/api-reference/stable-audio/audio-to-audio)

You can also use a MIDI clip or a loop on an instrument track as the reference. Undercut renders the instrument and its mapped outputs before track effects and mixer levels, including the performance's expression and instrument automation. If the print peaks would clip the collected WAV, Undercut lowers the entire reference together. **Review fit** returns the variation as a separate audio layer at the captured range. The original MIDI remains editable.

Select a returned variation and choose **Review fit** to trim it against the range captured for its reference. From a clip reference, **Add fitted take** opens the alternate in Take lanes with the current comp ready for comparison. From a track-loop reference, **Fit on new track** places a layer at the saved loop range. If the original performance or tempo changed, use the usual fit commands to choose a new destination. Working archives preserve the linked range. Standalone draft transfers carry the WAV for use in the receiving project.

In **Review fit**, choose **Compare in mix** to hear the current arrangement as A and the proposed fit as B at the project mix levels. For a clip, B uses the original track and **Use B in comp** adds and activates the fitted take. For a track loop, **Place B on new track** adds the layer you heard. Either placement takes one Undo. Closing Reference discards the temporary comparison.

Use **Audio reference → Prepare loop inside selected clip** to capture just the overlapping passage of a longer audio or MIDI clip. An audio variation opens for review against that captured passage in the original comp.

Set **Clip In** and **Clip Out** in beats from the start of the captured reference. **Use loop range** sets them from loop markers inside the reference. **Compare in mix** opens near the splice with the surrounding comp audible. **Use B in comp** applies the reviewed range.

Drag a saved take from the Generate list into a gap on an audio track. The preview shows where it will land and whether the whole take fits. Drop on the time ruler or below the last track to create an audio track at that position. Hold **Alt/Option** to place freely. The clip uses the take’s original duration, and one Undo removes the placement.

## Instrument parts and samples

Choose **Instrument or sample / Stable Audio 3.0**, then **Instrument part…** to draft a bass, drums, percussion, chords, lead or texture performance for a loop or section. Set the desired key and describe the part on its own. Undercut asks for the project's exact elapsed duration and supplies tempo and harmony as musical instructions. **Fit part** opens the returned waveform. Set In and Out, choose a new audio track or a clear range on an existing audio track, and use **Compare in mix** to hear that routing and processing. **Fit reviewed part** or **Place B on track** places the approved range with editable, pitch-preserving warp. [Stable Audio 3.0 prompt guide](https://stability.ai/guides/stable-audio-3-prompt-guide)

Select **Selected clip** in **Instrument part…** to use an existing audio or MIDI clip's range and tempo. For a MIDI clip, **Review MIDI notes** opens its written pitches, timing and velocities for editing before you attach the score. Undercut requests a part for that range and opens the returned take there in **Fit part**, ready to audition as an audio layer alongside the original clip. If you move the clip or edit the approved notes while drafting, review the affected timing or score before you generate.

Click **Project range** in the fit editor to use the same performance in a different section, the loop, or the full song range. To line it up with a manual part, select an audio or MIDI clip in the arrangement and choose **Selected clip** from that menu. The selected clip supplies the timing. **Place on track** chooses where the new fit goes. Each beat anchor keeps its offset from the start of the range. If an anchor falls outside the new range, edit it or choose a longer range. **Save fit draft** remembers the reference clip and fit settings alongside the original take.

Use **Clip level** in the fit editor to set the part’s gain before track effects. **Compare in mix** auditions that level through the chosen channel. Placing or updating the fit writes the level to the clip, and **Save fit draft** keeps it with the reviewed trim, pitch, and anchors.

Choose **Fade in** and **Fade out** in the fit editor to smooth the join before auditioning. **Compare in mix** plays the fades before the track effects. **Save fit draft** remembers the choices, and the placed clip keeps them as editable fades. Each edge is capped at one quarter of the clip. Use the arrangement’s fade handles to edit existing custom or linked fades.

Turn on **Adjacent bars** to hear the lead-in and exit with the rest of the arrangement before placing the fit. A new fitted track joins the current solo set when other tracks are soloed, so it can be heard alongside them.

In Reference, choose **Save comparison** to keep the two stereo prints, their labels and the chosen In/Out. Reopen them from **Generate → Take actions → Open saved fit auditions**. **Review fit A** or **Review fit B** restores the original source selection, anchors, pitch, level and fades for each fitted side. An in-place revision also checks that the original clip still matches. Use **Compare in mix** to hear the restored fit against the current arrangement before placing it. Working archives carry the prints and fit settings. Existing audio-only auditions still open for listening.

When the saved range or placed clip has changed, choose **Choose range** to reuse the fit as a separate clip. Beat anchors keep their offsets from the beginning. If the new range is too short, Undercut asks before opening the fit with those anchors cleared. The old audition remains available for listening.

When a hit drifts, turn on **Align beats**, click the source hit, and enter its project position as bar.beat.tick. Press **Return** while the waveform has focus to enter an exact source time and beat. Source In and Out still map to the destination ends. Undercut preserves the performance’s timing relationships between anchors. Click an anchor to change or remove it. To compare the even stretch with a corrected fit, hold the first alignment as A in **Part A/B**, add your anchors, then compare with B and place the version you prefer.

After **Source pulse**, choose **Suggest anchors** and select a straight grid or a saved project groove. Set the strength and choose **Add to review**. Nearby attacks get editable anchors. Earlier anchors and both ends stay fixed. Use **Compare in mix** to audition the fit, or **Undo** on the pulse row to restore the earlier anchors.

Select a MIDI clip that overlaps the fit range to use **Selected MIDI clip** in the same timing menu. Nearby source attacks follow the actual note starts of that performance, including its off-grid timing.

**Save an unplaced fit.** In the instrument fit editor, choose **Part A/B → Save fit draft**. It keeps the original take, trim, pitch, anchors and destination without changing the arrangement. Reopen from **Generate → Take actions → Open saved part fit**. If the old track has been removed or frozen, choose a new destination in the review. Working transfers include saved fits and their original audio.

Choose **Take actions → Reuse saved part fit** to put a saved fit on a new range after its original section, loop or reference clip moves. Pick the destination range and review the original trim, pitch and clip level. Saved beat anchors keep their offsets from the start. When the old offsets are unavailable or the destination is too short, Undercut asks before opening a review without those anchors.

Choose **Generate → Take actions → Compare saved part fits** to compare two drafts for the same role and beat range. Choose a new audio track or an existing track to hear both fits through the same effects and routing. **Place A** or **Place B** adds the heard fit in one undoable edit. The saved drafts stay in the library.

Use **Pitch → Set pitch shift** to transpose a fitted part in semitones or cents. For a held note, select its clean portion and choose **Measure source pitch**. Undercut displays the measured note and cents offset. Enter a target such as **F#1** and choose **Tune to note** to set the correction, then return to the source range you want to fit. **Compare in mix** and **Part A/B** audition the pitch correction together with the beat anchors.

Right-click an identifiable placed instrument fit and choose **Review fitted instrument part** to reopen its source selection, beat anchors and pitch. The clip’s own timeline range remains the target when you move the loop markers. **Update fitted clip** applies your changes to the same clip. In **Compare in mix**, A uses the placed fit and B uses the revision. **Update clip from B** applies what you auditioned. The track routing, clip name and gain edits carry over.

Newly saved fit drafts and auditions reopen at the same target through project saves and Working transfers, including fractional clip positions and tempo ramps. If the tempo or range changed, choose the new target before applying a fit.

Moving or copying a complete fitted part carries its source timing and beat anchors to the new clip position. Reopen the fit there to adjust pitch or clip level while keeping its current warp. Editing source boundaries or anchors refits the part to the current tempo.

After splitting or trimming a fitted part, reopen the resulting clip to review just its visible phrase. Pitch and level changes keep the backing warp and the exact cut boundaries, including cuts between source samples.

In that editor, choose **Other take** to review a different saved performance for the same instrument role. Set its own trim, anchors and pitch, then use **Compare in mix** to hear both performances through the placed clip’s track. Source gain points, rides and fade edges keep their musical positions on the replacement fit. **Update clip from B** applies the performance you heard in one Undo step. Both original takes stay in the project.

Undercut retries temporary interruptions while retrieving an accepted Stable Audio request. If the retries end or you stop waiting, open **Recover take…** in the project's Stable Audio take library. Choose the saved request to retrieve its result using the same Stability account and original request ID. [Stability AI result retrieval](https://docs.stability.ai/api-reference/audio-results/fetch-audio-result)

Choose **One-shot sample** for a short sound like a kick, bass hit, or texture. Describe the attack, body and tail, choose a duration from 1 to 15 seconds, and request WAV for editing. **To instrument** opens the selection and tuning editor for a chromatic Meridian instrument. **Take actions** still offers slicing into separate pads. **Add to timeline** puts the original audio at the playhead.

Use **Match section → Draft part arrangement** to set performance directions within the chosen target. The guide uses elapsed time from the target start and includes the tempo of each range. **Drafts → Inspect request** shows the exact prompt, model, revision and payload fingerprint before generation. The completed receipt records the decoded audio format, sample rate, channels, frames and duration.

With a MIDI clip selected, **Match section → Review MIDI clip for this part** proposes the clip's written notes within the instrument target. **Review MIDI track across this part** includes the selected track's overlapping clips. Edit and approve the score before generating. The request sends the approved text with the role and timing instructions.

Set **Section key**, **Mode**, and **Chord progression** on any part cue to include the harmonic change in the time-stamped prompt. A cue can inherit the brief’s overall key. When the same instrument role is retargeted or the guide is refreshed, named sections retain their approved harmony at the updated time and tempo. Review the received performance against that harmony before fitting it to your project.

In **Fit part**, use **Source pulse** to mark the detected attacks in the selected audio and check whether the early and late portions keep a similar pulse. Use those marks to choose an excerpt before stretching it to the arrangement. Changing In or Out clears the old scan so the visible result always belongs to the reviewed range.

In the same review, **Compare in mix** prints the target section with and without the fitted part at the arrangement's relative levels. Listen to the exact fit in Reference. **Place B on new track** applies the reviewed B fit in one undoable edit.

Use **Part A/B → Hold this reviewed range as A** to keep the current excerpt, then review another range or take for the same instrument part and choose **Compare held A with this range**. Both sides fit the same arrangement target and play with the same manual tracks. **Place A on new track** or **Place B on new track** uses the reviewed fit you heard.

## Full songs with Lyria

Choose **Full song / Lyria 3.5** for a song, with optional vocals and lyrics. Undercut saves delivered audio and its checksummed take record before decoding. If the app is interrupted during that step, reopen Generate to recover the audio already saved in the project. [Google music generation documentation](https://ai.google.dev/gemini-api/docs/music-generation)

1. Name the take, describe the arrangement, and choose a requested duration, key, and vocal or instrumental direction. Add your own lyrics if desired. **Match section** can use a selected clip or the current loop to set a requested duration. Matching a generated clip retrieves its original brief.
2. Choose WAV for lossless production audio or MP3 for a smaller download. Press **Generate** to send the brief and lyrics to Google. The DAW supplies the project tempo. Duration and tempo are musical instructions for the model. Lyria 3.5 handles each request independently.
3. **Audition** previews a saved take. **Take actions → Replace selected clip source** swaps a single unwarped clip in place and keeps its mix edits. **Take actions → Place new track in loop range** puts a trimmed clip at Loop In and keeps the full generated source. Undo restores the previous arrangement. Use **Reuse brief** to change the direction and generate another performance.
4. **Reject take** changes a library label. **Rejected** shows those takes, **Restore take** makes them available again, and **Take actions** can reveal the original audio or the request history. Working archives retain the label, original audio and saved comparisons. If an older version rewrote a take record when you changed its label, **Save project as** or **Save portable project** can recover it in the new copy when its original checksum matches. The copy keeps the current label.

## Reviewing and comparing takes

Select **Shortlist** on a take to mark it as a candidate. Choose the **Shortlist** filter to browse those takes, or use **Take actions → Compare with shortlisted take** to set up an A/B. Compatible shortlisted takes appear first in cue replacement menus. A Working project transfer keeps the shortlist along with the takes.

After an A/B, **Review take A** or **Review take B** opens the selected performance at the source range you heard. Review the excerpt against the selected audio clip, its named section, or the loop. Use the fit action to place it when you are ready. During a blind trial the review actions are hidden until the source identities are revealed.

Use **Save comparison** in a generated-take A/B to keep the ordered pair and its shared In/Out range. This also saves the exact source windows from **Compare with parent excerpt**, including a longer alternate's audible tail. In Generate, use **Take actions → Open saved take comparisons** to reopen one. The Working package carries the bookmark and both sources, and opening checks that the saved take records and audio still match.

From a compared-take excerpt review, **Draft alternate** prepares an editable Lyria brief for the range you auditioned. The draft carries the original native frame range and fingerprints for its source and take record. Review the brief before pressing **Generate**.

On a returned alternate, **Take actions → Compare with parent excerpt** opens the original source excerpt alongside the new take. The two versions share a start, and the shorter one has silence after its end. **Review take A** or **Review take B** takes the selected listening range back to the original audio for fitting.

Choose **Place A at playhead** or **Place B at playhead** in a named take comparison to put the selected audible In/Out range on its own editable audio track. The new clip keeps the source's native timing and remains linked to the original take.

Choose **Place A on track** or **Place B on track** to put that same source range on an existing audio track at the arrangement playhead. The track's effects, level, and routing apply to the new clip. Choose a clear range on an unfrozen audio track. Playback can continue while Undercut places the excerpt at the beat you chose. One Undo removes it.

Choose **Compare excerpt in mix** to hear the selected In/Out at the arrangement playhead through a chosen track. A plays the current mix, and B adds the excerpt at the project's level with the destination's effects and routing. **Place excerpt from B** commits the auditioned clip. **Back to take A/B** restores the selected source side and trim so you can try a different destination or take.

To compare or comp an excerpt inside the arrangement, select an unfrozen audio clip with no warp or pitch shift, set the playhead inside it, and choose **Add A as clip take** or **Add B as clip take**. The whole audible excerpt must fit inside the clip from that position. Undercut opens the extra take lane and preserves the existing comp until you choose what to use.

## Drafts and search

Open **Drafts → Save draft** to keep a brief before making a generation request. Load the named copy from **Drafts** when you return. It restores the direction, settings and attached guides and references. Working project packages carry these local drafts.

Use **Drafts → Export draft** to collect one brief and its images into a `.undercutdraft`. Import it in another project to create a new local draft with the same reviewed text, settings and cue notes. Cue titles and timestamps travel with the brief. Use **Match section** to bind it to a section in the receiving project.

To place a complete cue map, set the playhead and choose **Drafts → Place timed cues**. Review the proposed musical positions before placing them. Undercut maps the draft's elapsed times through this project's tempo and meter. It keeps matching markers and asks you to choose a clear span if an existing marker would split a cue. Placement adds editable song sections in one undoable edit. Undo and Redo update the open draft’s links and keep its text.

Use **Search takes** to find titles, brief text or section cues. The independent section filter includes **At playhead**, **Unassigned**, and named or archived sections. It uses section identity, so a take continues to match when you rename its section. Search, section and Available/Rejected filters work together.

Right-click a placed generated clip and choose **Reveal source take in Generate**. It selects the exact collected source, including for saved cue fits and fitted derivatives. Generate adjusts the filters only as needed to show that take.

In **Take lanes**, right-click an individual performance and choose **Reveal this take in Generate** to open the saved source for that lane. This also works when the base recording came from a microphone or another file.

**Review a generated stem in stereo.** In **Take actions**, **Measure original stereo image** reads the collected take. **Add new track with Parallax stereo generation** places it at the playhead with the editable *Mono / Wide upper air* insert. The same actions work on rejected takes. The source, brief and library status stay in the project.

## Guiding a generation

**Use MIDI as a score guide.** In Generate, open **Match section** and choose the selected MIDI score or loop score. Review the proposed note onsets, durations, voicings, velocities and controller ranges. Edit the text, then attach it to the brief. The **Score guide** button reopens an attached guide, and you can remove it before generating. Clicking **Generate** sends the reviewed text with the brief. The request and take records preserve the attached version. The original MIDI files stay in the project. Tempo, duration and notes are musical instructions to Lyria. [Google's Lyria music-generation guide](https://ai.google.dev/gemini-api/docs/music-generation)

**Give Lyria the harmony you wrote.** Under **Generate → Match section → Harmony guide**, choose selected MIDI, the matched section, or the named sections in Song In and Out. Undercut follows written note overlaps and shows inversions and ambiguous voicings. Review and edit the draft before attaching it. Lyria receives the reviewed text. The take keeps the local timing and source information, and **Reuse brief** restores it.

**Guide a generation with your rhythm.** Open **Rhythm guide** in Generate and measure the first one or two bars of selected audio or the loop. Edit the draft timing and accent directions, then choose **Attach guide**. Undercut keeps the source audio and measurements with the project. Only the reviewed rhythm text goes into the generation request. **Reuse brief** recalls the attached guide. [Google’s Lyria 3.5 input specification](https://aistudio.google.com/docs/models/lyria-3.5)

**Play back the feel of a generated take in MIDI.** From **Generate → Take actions → Capture groove from take**, choose up to two bars of original audio and audition the source range. Undercut compares its attacks at the original speed to the project grid starting at the playhead bar. Review the attacks, then **Save groove**. The template is available in the piano roll's **Groove** menu, with separate timing and accent strengths. Capture leaves the take in the library and keeps the arrangement clear.

**Draft from the arrangement.** Choose **Match section → Draft timed arrangement from song sections** to review the ranges between Song In and Song Out. Select each section to write its performance direction, then choose **Attach arrangement**. If you move or rename sections or edit the tempo map, open **Edit timed arrangement → Refresh from song**. Directions follow the same section markers. **Reuse brief** recalls the exact guide attached to the source take. **Take actions → Fit entire take to current Song In and Out** adds a pitch-preserving clip on a new track and keeps the original audio. Use warp markers to align individual events within that clip. [Google's timing and structure guide](https://ai.google.dev/gemini-api/docs/music-generation#timing)

**Fit an excerpt.** Open **Take actions → Fit excerpt to section or loop**. Drag the waveform boundaries or enter source in and out times in seconds. A submitted cue can fill the initial selection so you can audition and refine it against the returned audio. Choose a named section or the current loop, then select **Fit excerpt**. The new track uses pitch-preserving warp and keeps the original take and request linked through the collected source.

**Comp an excerpt into a recorded clip.** Select an audio clip and choose **Take actions → Add excerpt as take on selected clip**. Choose and audition the source range, then set its offset in quarter-note beats after the start of the clip. The offset starts at the playhead when it is inside the clip. **Add as take** opens the new lane. The current comp stays audible until you choose a range from the excerpt. The lane keeps the original Lyria source and follows the clip’s existing warp.

**Fit an excerpt to a comp window.** Select an audio clip and choose **Take actions → Fit excerpt as take on selected clip**. Select the source frames, then enter **Clip In** and **Clip Out** in quarter-note beats relative to the clip start. **Fit as take** renders a pitch-preserving copy for that part of the clip. It follows the destination clip’s existing warp, keeps the original generated audio and its request, and opens Take lanes with the current comp intact. Choose the fitted range when you want it in the performance.

In the same editor, choose **Compare in mix** to hear the current comp against the fitted excerpt through the project’s track effects. **Use B in comp** adds the fitted take and switches just the reviewed range in one Undo.

**Compare before committing.** In Take lanes, select the fitted lane and set the listening range. Open **Compare range** and choose **Track with effects** or **Full mix**. A plays the current comp. B substitutes the selected take for just that range. Both use the same timeline and processing and open in level-matched Compare. **Use range** commits the part you choose.

**Give Lyria a mood board.** Open **Images** in Generate, choose up to ten JPEG or PNG files, preview the collected copies, and select **Use images**. The copies are resized JPEGs made from the image pixels. Generate sends the displayed copies and your text, lyrics or attached guides. **Reuse brief** restores the same images from the project, and working project packages carry them along with their receipts. [Google's image-to-music guide](https://aistudio.google.com/docs/music-generation#image-to-music)

**Draft a section alternate.** On a take with a saved timed cue or section target, open **Take actions → Draft a section alternate** and choose a section still in the song. The draft uses the section's current tempo and duration, its saved cue direction, and the parent's key, voice and images. Review the draft and choose **Generate** for a fresh performance. The alternate keeps a local link to its parent and the parent's saved cue bounds. Use **Audition parent cue** to hear those original frames, or **Fit entire take to matched section** to place the alternate at the current section. [Google's timing guide](https://aistudio.google.com/docs/music-generation#timing)

Undercut requests WAV by default and saves the exact WAV or MP3 returned by Google, its brief, returned lyrics or structure, and the take's status. The take library shows the delivered format, and **Reuse brief** recalls the requested format. If Google returns multiple performances, Undercut saves each complete audio output as a separate take with its position in the response. New Lyria and Stable Audio returns record the checksum of each original file. Strict Working and Full exports verify those bytes. A refused or failed request keeps its brief and outcome. A request that returns no audio has a receipt only. The original returned source is retained even when a decoder is temporarily unavailable. Request history points to the recoverable source. The live service requires your own key. Local regression tests exercise request construction, processing returned audio, replacement, rejection and restoration with fixed test responses.

## Fitting section cues

**Fit several sections in one clip.** On a take with multiple timed cues, choose **Take actions → Review and fit section cues**. Audition and adjust the shared source boundaries against the original waveform. Undercut maps the reviewed boundaries to the current consecutive song sections, creating one editable, pitch-preserving clip on a new track. The source audio and request stay in the project, and the cue receipt records your reviewed frames and destination beats. Undo removes the placement in one step.

**Map an imported song to your arrangement.** Give the song range at least two named sections, including a marker at or before Song In. Import the WAV or MP3 into Generate and choose **Take actions → Map to song sections**. Matching WAV cue labels seed source boundaries. If a boundary has no usable label, Undercut estimates it from elapsed section lengths. Check the waveform, edit the shared boundaries, and choose **Full fit** to hear them in the mix. You can place one section, apply the complete fit, or save the draft for later. The original audio stays in the take library.

Turn on **Separate clips** in a new section review to place all cues as individual clips on one track. **Preview clips** uses the chosen track and the fade settings for each cue. **Place section clips** keeps the reviewed source ranges and opens the clips for individual edits. Choose a new track or a clear span on an existing audio track. The whole placement takes one Undo, and saved drafts retain the mode.

**Revise a placed fit.** Right-click a placed Lyria section fit and choose **Revise saved section fit**. Use it on a saved fit whose warp and take lanes still match the cue receipt. The waveform opens at the last reviewed source frames. Apply the revision in place on the same track and use Undo or Redo to switch versions. Each revision retains its own receipt.

Choose **Find attacks** in cue review to look for a clear transient near the selected cue’s source boundaries. The menu shows the proposed source time and shift. Select a suggestion to move the shared boundary in the draft, then hear the result before fitting or refitting.

Choose **In mix** to hear exactly what **Place this cue** would add. A is the current mix and B adds only the selected cue at its reviewed pitch, gain, and timing. Both use shared peak protection. Choose **Full fit**, or **Compare → Preview full fit in mix** when revising, to hear the entire fitted take.

For a new cue, full fit, or set of separate clips, choose **Place fit from B** in Reference. Undercut places the editable fit you heard with its auditioned source frames, destination, warp, level, and fades. One Undo restores the prior arrangement. If the mix or a source file changes, audition the fit again before placing it.

Set **Transpose** from −24 to +24 semitones and adjust **Clip gain** in the cue review. **In mix** plays the proposed key and level against the arrangement. **Source cue** plays the original. Fit and revision comparisons store the selected pitch and clip level with their frame boundaries.

Choose **Save draft** to keep the cue’s source frames, pitch, level, and destination before committing. Reopen it from **Generate → Take actions → Open saved cue draft**. Undercut checks the source and destination against the saved draft. Working project archives carry the draft alongside its collected take.

Use **Generate → Take actions → Compare two saved cue drafts** to hear both alternatives through the current mix. Choose A and B, then **Entire fit** or a shared named cue. For one cue, both drafts must share the same destination, so each plays through the same track effects and routing with its own source frames, pitch, gain, and fades. The reference player uses their relative project levels with shared peak protection.

In that comparison, select the side you want and choose **Apply draft A** or **Apply draft B**. Undercut places or revises the exact editable fit you heard, with one Undo and both drafts available. The comparison's In and Out controls change listening only. Use **Review draft A** or **Review draft B** to reopen the corresponding saved draft for further editing.

Use **Generate → Take actions → Analyze original take quality** to inspect the source before fitting it. Render Analysis measures decoded sample peaks and reconstructed true peaks separately. Integer WAV, AIFF, and FLAC files also show auditionable runs of at least three same-polarity PCM samples at the digital rail. MP3 and floating-point files still have decoded peak measurements.

Select a passage and choose **Review excerpt** to open the same source region and listening context in the take editor. Adjust In and Out to fit it into the arrangement, add it to a take lane, or draft an alternate. **Draft alternate** uses the edited native frame bounds.

Choose **Place this cue** in cue review to put the selected section on its own audio track at the named section’s start and end. The clip retains the reviewed source frames, transpose, and gain. Use it to bring one passage into an otherwise manual arrangement or layer an alternate over a placed fit.

Choose **Cue destination** to add the cue to an existing unfrozen audio track, or create a new track feeding Master or a group. **In mix** includes the same strip effects, routing, and automation as placement. Named drafts retain their chosen destination.

Right-click a placed single cue and choose **Review alternate for this cue**. Use **Other take** to select an alternate for that named section. **In mix** compares the current clip with the proposed replacement through the same track. **Replace this cue** updates that clip in place. Undo restores the prior fit and its source.

When a fitted cue moves with its named section and keeps the local tempo, use the same review to reopen its existing source frames, warp, and fades. A new revision keeps the earlier receipt with the original source.

After comparing the two versions, choose **Update cue from B** to apply the exact replacement you heard, with one Undo. Reference's In and Out controls change listening only. Choose **Review replacement** to reopen those frames, pitch, gain and fades for further editing. If the project or saved take has changed, compare it again.

Use **Save draft** in a replacement review to keep that version for later. Saved replacements share the current clip’s destination, so you can compare two drafts through the same track and return to either set of edits. A Working project transfer includes their reviewed audio and the placed source. A replacement draft checks its original clip and receipt when reopened.

Set **Fade in** and **Fade out** for each cue before auditioning or placing it. Lengths follow the destination tempo map, and fades on short cues are capped to a quarter of that cue’s duration per edge. A named draft retains each section’s fade.

In that review, choose **Compare** to hear the current fit against the draft at matched loudness. Pick the selected cue or the entire fit, through the track effects or full mix. **Refit clip** applies the revision after listening. The project keeps the comparison under **Comparisons/Cue fits**.

Reopen those prints from **Compare → Saved comparisons** in the cue-fit review. In Generate, select either take from the comparison and choose **Take actions → Open saved cue comparisons**. The Reference desk uses the recorded A/B order and verifies the collected audio before playback.

Choose **Other take** in a saved cue fit to try another retained performance of the same ordered sections. Review its own source boundaries or compare it against the current clip through the same track or mix. **Apply take** switches the source and warp in place and records a new cue receipt. The previous source remains available and you can undo the switch.
