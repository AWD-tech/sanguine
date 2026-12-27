# Sanguine booth setup

## Test the routing before bringing up the PA

1. Connect the audio interface, mixer and players. Install any required macOS drivers. Turn down the amplifier and headphone levels.
2. Open **Studio → Cue**. Choose the output and a routing mode, then click **Apply routing**. Changing the route briefly interrupts playback and is disabled while recording.
3. Load two tracks. Play the first through the master. Lower the second deck's channel fader all the way, press **Play** on it, then select its **Headphone cue**.
4. Start with the cue/master mix at 0% master. Slowly raise the headphone level. Confirm the second track is audible only in headphones. Bring the blend toward 100% to check the master.
5. Test all four deck cues, the crossfader and a short recording. Confirm no cue audio entered the recording. Recheck the route after any cable or device change.

| Mode | Speakers | Headphones |
| --- | --- | --- |
| Stereo master only | Default stereo pair | No separate cue |
| DJ splitter | Left output, summed mono | Right output, summed mono |
| Separate stereo pairs | Chosen pair, for example 1 + 2 | A different pair, for example 3 + 4 |

Use a DJ splitter that separates left and right, since an ordinary stereo duplicator sends both signals to both destinations. Match the labels on the cable to the routing above. For independent pairs, choose a specific device exposing at least four output channels. If speakers and headphones use different devices, combine them in macOS Audio MIDI Setup as an Aggregate Device and verify its channel order. The output bus uses one Core Audio clock.

The cue includes the deck's stems, effects, EQ and filter before the channel fader and crossfader. The headphone level has no effect on the master. A splitter route is pinned to the selected interface to prevent cue audio from following a system default change. After an unplug, reconnect the device, click **Refresh** and apply the route again. A new session starts with the stereo master only.

## Players and mixer

In **Studio → Hardware**, select the MIDI input, device preset and correct MIDI channel, then click **Apply**. Marked inputs remain connected. If several players share an endpoint, give each a different MIDI channel. **Undo** restores the map from before the last preset application for that input during the current connection.

- **CDJ-3000**. Choose Source → Control Mode on each player. Assign its preset to a physical deck from 1 to 4. The map includes play, cue, browsing, loading, hot cues, loop in/out, reloop, sync, quantize, tempo, needle search, platter touch and velocity, rim nudge, key controls and beat jumps of 1 to 64 beats. The [CDJ-3000 MIDI message list](https://downloads.support.alphatheta.com/software_info/dj-players/CDJ-3000/CDJ3000_MIDI_Message_List_J108.pdf) defines the control numbers.
- **DJM-A9**. Enable MIDI and set cue buttons to trigger mode. The preset maps channels 1–4 directly to decks 1–4. It includes EQ, color filter, channel levels, CUE A, headphone blend and level, crossfader and master volume. Avoid applying a fader or EQ twice through both the app and hardware mixer. See the [DJM-A9 MIDI message list](https://www.pioneerdj.com/-/media/pioneerdj/downloads/midi-mapping/djm-a9/djm-a9_midi_message_list_e_10.pdf).
- **Other MIDI equipment**. Select a target, press **Learn** and operate the control. **Forget** removes the assignment. Choose the relative or center-64 jog action according to the encoder. The 298 actions include independent stem pads, FX, key controls, headphone cue and sampler banks. Learned mappings and presets save by MIDI device ID. Choose **Disconnect all** to release inputs.
- **Lights**. Choose an optional MIDI output under **Pad lights** only if the device accepts on/off feedback on the same MIDI notes it sends. Avoid looping this output back to a MIDI input. The app sends state changes for play, sync, key lock, loop, quantize, hot cues, headphone cue and stem pads. Choose the output again after reconnecting.
- **Display**. Click **Open deck display** and move the monitor window to a second Mac display. It shows all four track titles, play states, BPM, position, cue and vinyl status. Proprietary CDJ HID mode and built-in deck displays are unsupported. The presets use the published MIDI controls.

## Relative vinyl control

1. Feed a stereo control record or control CD into an interface through the correct preamp or mixer route. Keep the timecode itself out of the loudspeaker mix. Use two independent channels per player. Disable mono summing and audio processing on the input.
2. In **Studio → Vinyl**, choose an input and assign a stereo pair to each controlled deck. Up to four decks can follow one interface, using pairs from its first 16 input channels.
3. Choose the carrier frequency for your media. Supported choices are 1000, 1200 and 2000 Hz. See the [Mixxx technical explanation](https://mixxx.org/news/2021-12-22-dvs-internals-pt2/) for examples.
4. Press **Start / apply**. Allow the macOS microphone permission for the audio interface if requested, then press the button again. Only enable input with a valid stereo timecode signal. Analysis happens locally and the input is excluded from the master recording.
5. At normal speed, check the live readout for approximately +1.00×. If motion is backwards, select **Invert** and apply again. Check both input levels, source routing and the carrier setting if the reading jumps or stays at zero.
6. Load a track and press **Play**. The deck follows speed and direction, including reverse motion. Use on-screen cue points to choose the starting position. Pause the deck before **Stop input** if you want to keep it stopped when internal playback resumes.

This is relative mode. It tracks the stereo carrier's phase change and does not decode an absolute needle position. While vinyl is active, the record controls playback speed and pitch. A lost input stops motion after a short timeout and the deck remains armed. Verify behavior with your own records and interface before a set.

## Verification

Run `sh tests/booth.sh` to test split and independent outputs, isolation with a deck fader down, input loss, inversion and 45 synthetic signal cases. Run `sh tests/studio.sh` to test MIDI profiles, virtual device input and lamp output, disconnects, mapping persistence and skins. These tests use generated signals and virtual MIDI devices. Physical players, mixers, multichannel outputs and timecode media require a booth check.
