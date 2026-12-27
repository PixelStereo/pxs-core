# Changelog

Versions follow [semantic versioning](https://semver.org). A change of what goes on the wire, of a limit, or of what a
decoder accepts is breaking unless it only makes a decoder stricter for packets no conforming peer sends.

## Unreleased

- C interface: the controls page. `pxs_control_hub_*` is `controls::Hub` for a host that moves the bytes itself and takes each message of a client with its own engine; `pxs_control_read`, `pxs_control_edit`, `pxs_controls_tidy` and `pxs_control_filter_catalog` are the model of a control. Dart `PxsControlHub` and `PxsControls`. `pxs_physics_homing`, Dart `PxsPhysics.homing`.
- `controls::Control`: a filter of a kind this version does not have is left out of a tile; it became an average.
- `controls::Hub`: a message a browser cut into fragments is read (`websocket::Reader`; it closed the connection). `Delegate::takes`: the application takes a message before the hub reads it. `setMaxClients`, and `setPingInterval`: a client that says nothing is asked whether it is there, then dropped. A client that left the controls (`leaveControls`) is not told the current page any more.
- **Breaking:** DMX universes have the protocol's own numbers everywhere (`dmx::Universes`, `device::Patch`, `Output::wireUniverse`): Art-Net from 0, sACN from 1. An Art-Net patch saved before means one universe higher.
- `ui::XYPad::swing`: with `spring`, the point let go of goes back to its default on a spring, from the speed of the hand, swings and rests; pressed on its way, it is caught. `physics::swinging(inertia)` gives its settings. C `PXS_UI_INERTIA`, Dart `PxsUiOption.inertia`.
- `controls::Physics::home` (`"home"` in its JSON): let go of, the numbers of a control go back to its default, not to where the finger last was.
- `pxs::ui`: a value set at once (a double click, a key, a typed number) says `Edit::Update` between Begin and End, as a drag does. An application that listens to Update alone missed them.
- `pxs::ui`, new widgets (`play.h`): `RangeSlider` (two numbers on one bar), `AngleDial` (an angle without an end), `JogWheel`, `StepGrid`, `PadGrid` and `Piano` (several fingers, velocity), `TapTempo`, `HoldButton` (acts once held). `color.h`: `GradientEditor`. `Fader::spring` and `XYPad::spring` go back to their default when let go of; `XYPad::round` is a disc. All are in the C interface and the Dart package (`pxs_ui_get_color` is new), and on two new pages of the gallery.
- Art-Net's timecode (ArtTimeCode): `timecode::artnet` reads and writes it, a Timecode device may be patched on a DMX endpoint to receive it, and `pxs-timecode-server --artnet-in 6454` follows it.
- `dmx::Sources` follows sACN's universe synchronization: the levels of a source that synchronizes its universes wait for its Sync packet and change together (`synchronize`, `syncUniverses`, `dmx::Sync`). `dmx::decode` refused those levels: the source was not heard at all.
- `ui::setDecimalSeparator`: the shared widgets write numbers with the mark the host asks for ('.' or ',').
- `controls::Hub`: the page names the controls a hand holds (`hb`), so that a control with a physics is not let go under a hand that rests.
- `device::Inputs` (`device/inputs.h`): which address of which device a received OSC, MIDI or DMX message is for, and its value there. It was pxs-qt's.
- `net::UdpSocket` and `net::Address` carry IPv6: a socket opened on every card hears and sends both, on the same port (`Options::ipv6`). `Address::parse` reads `fe80::1%en0` and `[::1]`; an application's OSC goes to `[::1]:9000`. `net::OscService` hears OSC over IPv6 and answers there; `addTarget` takes an IPv6 address.
- C interface: `pxs_ui_*`, the shared widgets for a host that is not C++ (provisional); Dart `PxsUi`. `ui::Surface::remove`.
- C interface: `pxs_remote_write` and `pxs_oscquery_write`, the OSC packet that writes a device's node, with the rule of `net::OscQueryClient`; Dart `PxsRemoteTree.packetFor` and `packetOf`.
- `ui::PointsPad::follow`: a ball in a hand is where the application's physics brings it, not under the finger.
- C interface: `pxs_ui_set_ball_color`, the colour of one ball of a points pad; Dart `PxsUi.setBallColor`.
- `ui::Slider::Style::Bar`, one flat bar for a dense panel, with an optional gradient; `ui::Number::setLimits`, what may be typed past the ends of a bar.
- C interface: `pxs_ui_secondary`, a right click (the control goes back to its default); Dart `PxsUi.secondary`.

- **Breaking:** `interaction::SharedChain` takes the filters (`std::vector<Stage>`), not an `Interaction` that holds them; `Processor::step(filters, master, dt)`. Nothing is copied at each frame any more.
- **Breaking:** `EventLog::append(channel, message, now)`: the journal no longer joins equal messages, each is a line; `Entry::repeats` and `Counters::merged` are gone.
- **Breaking:** `interaction::Processor::input(raw)`: the interaction it took is gone, it was not used.
- `pxs-headless serve` is `pxs-timecode-server`: same options, same addresses.
- C interface: `pxs_oscquery_origin_allowed`, the rule of `net::OscQueryServer` for a host with a WebSocket server of its own; Dart `PxsTree.oscQueryOriginAllowed`.

- `scenario::review`: what to look at in a show before it plays (missing references, targets two timelines share, unused scenes). It was pxs-qt's.
- MIDI outputs: of two controllers of one model, the one unplugged no longer passes for connected.
- Windows: the command-line programs read and write paths and arguments in UTF-8, accents included.
- `PresetLibrary::fromJson` reads every preset and scope: past 10,000 presets it dropped the others without a word, and the next save lost them.
- `scenario/runtime.h`: the variables on their way and the heartbeat of their sources (`VariableInputs`), the timeline that drives an address (`Drivers`), the cues that hold a timeline and their release (`Holds`), how a preset's entries fade (`presetRamp`). They were pxs-qt's.
- `scenario::Document`: a show as it is saved (timelines, cues, rules, variables, presets, recorded inputs), read whole or refused. It was pxs-qt's; the format is the same.
- `scenario::hasFeedback` (rules that lead back to where they start) and `scenario::Reading` (how a variable reads its source: mapping, response time). They were pxs-qt's.
- `device::patching::announced` and `nameByServer`: what a device the network announces becomes in the registry.
- `net::DmxReceiver`: Art-Net and sACN heard on one network card (the levels, the Sync packets and their groups, the timecode). It was pxs-qt's. `net::UdpSocket` says the card a datagram came by (`arrivedOn`), joins its groups on a card while it listens on all (`groupInterface`), and sizes what it receives (`receiveBuffer`).
- `device::MidiPorts` (`pxs-core::device_midi`): the MIDI ports of the devices, opened, listened to, and taken back when a controller returns. It was pxs-qt's.
- `device::DmxBoard`: the DMX outputs as endpoints, the levels of the circuits and the universes they make; the message of an event (`tree::toOscMessage`); `hostPort`, `parseHostPort`. They were pxs-qt's.
- `net::DmxThread`: the DMX outputs streamed on a thread of its own, for an application whose loop may stall. It was pxs-qt's `Sender`. `net::DmxSender` opens an output again when its network card comes (back), and tells when its state changes (`stateChanged`).
- `animation::keepCaptured`: tracks edited while they play keep the values a first key "current value" started from.

### Fixed

- Controls hub: a button held on a phone that lost its network is let go after 4 s without a word, as `hb` promised; it stayed on until the connection was closed.
- `interaction::Runner`: a message that chooses a scene or a mode is compared with what the target holds now, not with what the interaction wrote last: asked for again after another was chosen by hand, it had no effect.
- `dmx::Output::universeProblem` and `device::DmxBoard::patchProblem`: a universe that the protocol of the output does not have (0 in sACN, 32768 in Art-Net) is said, not accepted and never sent. `pxs-dmx-console` refuses such a fixture, and says what a project has in the dark and why an output does not send.
- `app::nestedWithin`: whether a JSON text is nested within a limit. `pxs-dmx-console` and `pxs-cue-player` refuse a project nested too deep; it ended them.
- C interface: `pxs_tree_apply_packet` says that the output is not told of what it wrote.
- `net::OscQueryClient`: one value that a device does not answer no longer loses the whole device. It is left alone, asked again half a minute later, and only a device that no longer says who it is or what it holds is `failed`.
- `net::OscQueryClient` opens its WebSocket again when it closes, every three seconds: the signals of the device were never heard after that.
- `oscquery::parseHostInfo`: a device that does not say `OSC_PORT` hears OSC on its HTTP port, as the OSCQuery proposal says. Every write to it was refused.
- `net::OscService` asks its WebSocket clients every ten seconds whether they are there (`ServiceOptions::pingMs`) and drops those that neither say nor read anything: tablets asleep held the 32 places for ever.
- mDNS: `net::Announcer` says on each network card the addresses of that card only (RFC 6762, section 6.2), and `mdns::Browser::setLinks` makes a device with several cards be found at an address of a network this machine is on.
- An OSC color (`r`) or MIDI message (`m`) out of the unsigned 32-bit range is held to it: -1 went out as 0xFFFFFFFF.
- `net::DmxSender`: an output whose network card was not there, or went, never sent again; the per-channel sACN priorities are no longer sent when every channel is ours
- Sequences: splitting a group of steps keeps what the score said of the group (its scene, its section, the variables that hold it, its release), which was lost
- Sequences: a step that a variable may hold back, or that is released, is no longer a base to simplify the next one against (`staticRecall`)
- `timecode::TcClock`: a frame still on its way when a clock stopped following its input no longer moves the clock made here, nor changes its rate
- Animations: one rewound (or sought) while it was paused still plays what is at that place once it was saved and opened again, or recalled by a preset
- `device::Registry`: a device that has the name of the endpoint it is on (a MIDI device called as its port, whatever is found on the network) no longer gets that endpoint's id: removing one took the other's place, and a project saved with both was refused when it was opened. `idFor` is no longer public
- Controls: a minimum typed above the maximum no longer leaves a step wider than the range made of it (a slider that could only be at its two ends until the project was opened again)
- Controls hub: when a phone sends more than the hub takes in a second, each finger's last word on a pad of several points is kept, not only the last finger's
- `dmx::encode` (sACN): a source name longer than 63 bytes is cut between two characters. Dart `Osc.decode` reads an address that is not UTF-8 (the network may send anything); it threw another error than its own.
- `net::Discovery` marks what this very program announces (`mdns::Device::own`), whatever name it was left with: an application that listed the devices of the network knew itself by a name that may now be another's.
- C interface: `pxs_tree_add_node` for an address already declared replaces what was there. Its ranges were added to the old ones, and what the new declaration left out (a default, the function that writes it) stayed the old one's. C++ `tree::Tree::declare`.
- `interaction::Runner::setGraph`: a node moved on the graph's page, or edited elsewhere, no longer writes every destination again over what moved its target since. A document loaded still does.
- `interaction::Runner`: groups that hold each other in a loop go to the top level, as one that would hold itself did; a number far past the last choice of a target is its last choice, not its first.
- `midi::Listener::rescan`: a controller plugged in or out leaves the others open. They were all closed and opened again, and what they sent meanwhile was lost (a note let go, a fader).
- `net::Announcer` asks for its name before it announces it (RFC 6762): two applications of one name, a show's main and backup machines, were one device that went back and forth between the two. The second is now "name (machine)". An application is found about a second after it starts.
- `net::Announcer` and `net::Discovery` follow the network cards: started before the network was there, or a cable plugged later, they were neither found nor finding until the application was started again.
- `filter`: a Damper with a short response or a strong damping went off to infinity; every setting its editor gives settles now. Hold lets a fade through as a fade, `a` seconds later, not as steps. An Envelope struck again more softly goes on from where it is. A stage switched off then on starts from the value of then, not from what it held (a Toggle keeps its side).
- `animation::Player`: the keys at the place a Rewind or a Seek put a paused or stopped animation are played by the Play that follows (`timeline::Transport::placed`); they were skipped.
- `tree::PresetLibrary::updateFromLive` with an `AnimationStore`: an address that is no longer animated loses the animation the preset had for it; the next recall started it again.
- MIDI ports of the same name (two controllers of one model on macOS) are told apart: the second is "name 2". Each message of the first was heard twice and the second one was never heard, nor sent to.
- `scenario::Graph::setRules`: a rule that an edit moved (one added or removed before it) keeps its launch that waits and its minimum interval; only a rule at the same place did.
- `ui::Surface::tick`: a host that removes a control from its `onEdit` while a ball moves read freed memory.
- `App::save` said true and wrote a file without its presets (or its interactions) when they were past 16 MB. They are written whatever their size, up to `App::kMaxProjectBytes` (256 MB) for the whole file; past it `save` answers false and leaves the file as it was. A project without "interactions" has none: those that were there stayed.
- `sequence::Sequencer`: the actions of a group go in the order of their waits when time comes late (one long frame) or a jump plays them; the later ones could go first, and the state left was the wrong one. The post-wait of a group counts from the end of its timeline, not from its last action. Deleting the step last played keeps the playhead where it was: GO went back to the first cue.
- `mdns::Browser` builds with GCC 12 again (Debian 12). A CI job builds with it.
- `TimecodeRouter`: a sound card unplugged is let go, said missing, and opened again when it is back; LTC went on into nothing. `audio::Stream::connected`, `TimecodeRouter::AudioDevice::connected`.
- `timecode::TimecodeRouter`: a MIDI port unplugged during a show is told, and opened again once it is plugged in; it stayed "Sending MTC" and silent. `TimecodeRouter::MidiPort::connected`, `midi::Output::connected`.
- MIDI ports on Windows are found again when their rank in the list changed.
- Controls: a phone that sends more than 300 messages in a second (all it had kept while its network was away) no longer leaves a button pressed or a fader short of where the hand ended: past the limit, the last word on each control is kept and taken at the next step.
- `controls::Hub`: a phone that lost the network with a finger on a button left it on; `closed` and `reset` let it go, unless another client presses it too.
- `controls::Hub`: the addresses that gave a wrong code are forgotten after a minute; the list grew for ever.
- `sequence::Sequencer`: a recall that throws no longer stops time for every sequence.
- `Tree`: an observer may remove the node it is told of (`changed`, `fire`, `setLocked`, `setLockedPaths`): the next ones read what was freed. They are not told of it any more. A handler that throws no longer leaves the tree writing for ever.
- `ui::Number`: a step no decimal writes exactly (a third) shows 4 decimals, not 9.
- `ui::Number`: a value typed with its unit and no space ("5%", "4s") is taken.
- `sequence::groupTogether`: a group taken into a new one keeps the pre-wait and the description of its first action and the post-wait of its last one. They were lost, and the actions fired early.
- `net::OscQueryClient` asks at most 8 things at once, the rest waits: a client that followed some 130 values or more opened a connection for each, the device refused some, and the client was lost (`failed`) without one value.
- `device::Registry`: an id near the largest one in a file no longer gives the next device or endpoint the id 0.
- C interface: `pxs_filter_chain_step` of a Curve whose keys were taken away lets the value through (the keys of the frame before stayed); `pxs_interactions_set` answers `PXS_ERR_REFUSED` when no more can be added.
- `controls::Control::applyProps`: a `count` larger than an int is bounded (its conversion was undefined); the name of a filter is cut between two characters.
- `dmx::Sources`: an sACN packet that comes late just after the sequence number wrapped (254 after 0) is refused (ANSI E1.31-2018, 6.7.2); it brought an old level back.
- `pxs-headless`: ends properly on SIGTERM (and Ctrl-Break on Windows), as it did on Ctrl-C.
- `animation::Registry::control` before the first frame of an animation just made (Play, Pause, Speed, a loop mode): it starts first. Its keys at the start were not fired and its "current value" was not read.
- `animation::TreeSink`: a colour, and a point held by one node, start from their current value. They jumped to the placeholder of the key.
- `interaction::Interaction::movesOverTime`: a Remap does not (it asked for frames for ever).
- `interaction::Runner::addInteraction` answers 0 at `kMaxInteractions`, as it says: a project with one more could be saved and not opened.
- `net::OscService`: a handler of the application (a node's `set`, `received`) may stop or destroy the service that called it; it went on using what was freed.
- `Tree::add(path, Parameter)` over a node whose parameter is being written: the parameter replaced lives until its write returns, as one that is removed does.
- `tree::toOscArguments` with a type string that has arrays (`[ff]i`): the brackets have their (empty) argument, as the codec wants, and `Tree::apply` leaves them out of the values. The values after a bracket were shifted.
- `App::save` writes beside the file, then renames: a disk that is full, or a program killed while it saves, leaves the last good project where it was, and a write that failed is no longer said to have succeeded.
- `mdns::Browser`: the address of a host is forgotten when its time to live ends; a device that changed address was found at the old one.
- C interface: `pxs_remote_leaves` escapes control characters in the paths (a device that names a node with a newline made invalid JSON).
- `device::toJson` and `Registry::toJson` threw for a name that is not UTF-8: it is written with U+FFFD, as everywhere else.
- `sequence::documentFromJson`: a file that uses the largest id no longer gives a sequence the id 0, or one already taken.

### Added

- `pxs-headless link`: parameters of one application drive those of another, now and at each change.
- `app::readFile`, `app::writeFile` (`pxs/core/app/file.h`): the safe writing of `App::save`, for an application with a project of its own.
- `apps/`: `pxs-timecode-server`, `pxs-dmx-console` and `pxs-cue-player`, whole applications on pxs-core alone, and their tests.
- `App`: interactions (`map`, `interactions()`, `midi()`), kept in the project under `"interactions"`; `store(name, only)`, `recall(Preset)`, `finishFades()`. `pxs-core::app` is installed with the package.
- `net::UdpSocket` (`pxs/core/net/udp.h`), `OscService::addReceiver`, `net::broadcastAddress`.
- `dmx::Output` (`pxs/core/dmx/output.h`) and `net::DmxSender` (`pxs/core/net/dmx_sender.h`, module `pxs-core::dmx_net`): what pxs-qt's `DmxOut` does, without Qt.
- `interaction::TreeHost`, `eventsOf`, `fromOsc`, `fromController` (`pxs/core/interaction/bridge.h`, module `pxs-core::tree_interaction`).
- `interaction::Runner::needsFrames`, `onActivity`, `learn`; `tree::PresetPlayback::cancel(path)`.
- `pxs-core::ui` (`include/pxs/ui`, #73): widgets without a toolkit — knobs, sliders, faders, pads, meters, a graph, switches, choices, buttons, text, colour, multi-sliders, envelope and curve editors, with one look, played with a mouse, fingers or a keyboard (`Surface`) — with themes and a renderer-neutral draw list, and `pxs_example_widgets`, their SDL3 + cairo gallery (`-DPXS_CORE_BUILD_WIDGETS_DEMO=ON`).
- `pxs/core/controls/control.h` and `filter_runner.h` (module `pxs-core::controls`): the controls of a page an operator plays (a slider, a switch, a selector, a button, a color, a pad, an envelope, a row of sliders, a pad of points, some words, a group), as the application keeps them and as the page is told of them: `Control` with its JSON (`toJson`, `fromJson`, `wireJson`, `applyProps`: read whole or not at all, every number within its bounds, text cut by characters, ids as text), its macro `Target`s, the `Ball`s of a Points control, its `Physics`, the filters of a tile (`cleanFilters`, `filterCatalog`) and their run (`FilterRunner`). It was the model of pxs-qt's controls server, in `QString` and `QJsonObject`.
- `pxs/core/controls/list.h` (module `pxs-core::controls`): the list of a page's controls and what is done to it, as pure functions on a `std::vector<Control>`: keys, groups, add, update, remove, move, grid layouts, the values the page sets (each change fed by its address), and the controls that are views of a parameter (`forParameter`, `forParameters`, `forPhysics`, `fillBound`, `setBound`, `setTargets`, `fillFeedback`, `setBoundColor`). What a view reads and writes is a `ParameterSource` (`std::string` paths, `Value`). It was the list of pxs-qt's controls server, in `QString` and `QJsonValue`. One change from it: a switch (or a Toggle view) whose parameter holds a number is on when the number is not 0 (OSC sends a switch as an integer); the Qt list read only a boolean.
- `pxs/core/controls/hub.h` (module `pxs-core::controls`): the server of a controls page without its sockets. `Hub` reads what a connection sends (HTTP, then the WebSocket of the same port), asks the application for its controls and what is set on them through a `Backend`, and says what the page needs to be told: the list, the values that changed, the filters of the tile being watched, the current page. It keeps the code (4 to 32 letters or digits, compared in constant time; eight wrong ones from an address lock it for a minute), the same-origin rule, the connections that say nothing (dropped after 10 s), the size of a frame, 300 messages a second a client, undo and redo of the page, the clipboard, and the physics of the controls that have one. The transport is the application's (`open`, `receive`, `drain`, `tick`, `stepPhysics`); time is given, never read. An application adds its own pages and messages through a `Delegate`. It was the server of pxs-qt's controls page, on `QTcpServer`.
- `animation::Host` and `animation::TrackModes` (`pxs/core/animation/host.h`): what a timeline editor asks of the application that holds the timelines (the numbers a holder can drive and where each is now, the colours and points, the filtered signal of a track), with the defaults for the wave's center, a target's declaration and the ways a track can drive it (a number is interpolated or held, a switch or a choice is held, an action takes flags only). Paths are UTF-8; it was `TimelineHost` in pxs-qt, with `QString` paths.
- `midi::Output`, `Input`, `SharedInput`, `Listener` and the port lists (`pxs/core/midi/ports.h`, module `pxs-core::midi_ports`): the MIDI ports of the machine and of the application (virtual ports shared by name, the hardware inputs listened to and looked for again by `Listener::rescan()`), moved here from pxs-qt's Qt layer, with `std::string` names. They need an RtMidi (`PXS_CORE_BUILD_RTMIDI`, or the application's own named by `PXS_CORE_RTMIDI_TARGET` before `add_subdirectory`); without one `available()` is false and every `open` fails with "built without MIDI". The bundled `pxs-core::rtmidi` is installed with the package when it is built.
- `interaction::label`, `describe`, `sourceName`, `midiKindName`, `conditionOpName`, `stageName` and `stageSpan` (`pxs/core/interaction/describe.h`): how an interaction, an event and a filter stage are told in words, and the range a stage lets out. Plain UTF-8, so a Qt panel, a web page and a terminal read the same text.
- `dmx::Sources` (`pxs/core/dmx/sources.h`): the streams of the DMX sources of a network and the level of a universe they make: Art-Net senders (address and port) and sACN sources (CID) kept per universe, the packets that come late refused, a stream that ends forgotten, the live ones merged by sACN priority and then HTP or LTP, the application's own told from the others. No sockets and no clock (the caller says the time), moved here from pxs-qt's DMX monitor, with a test of each rule.
- `signal::TestSignal` (`pxs/core/signal/test_signal.h`, module `pxs-core::signal`): the test signal of an audio output (white and pink noise, a tone, a beep of 200 ms each second), one mono stream at -30 dB by default, no sound card needed; moved here from pxs-qt's audio test player, with a test of its frequency, its beep, its centring and its pink slope.
- `RemoteNode::toParamInfo` reads a colour published one node each: a number at `<colour>/r|g|b` that says `color.rgb.r|g|b` has `colorComponent` set, so a view of it is a view of the whole colour (what pxs-qt's own client tree did).
- `RemoteTree` test of the shorthand a device may write (one `RANGE`, `UNIT` or `DEFAULT_VALUE` for every argument of `TYPE "ff"`, `null` in `EXTENDED_TYPE`), moved here from pxs-qt's Qt test.
- `oscquery::describeNode(tree, path, &node)` (`pxs/core/oscquery/description.h`): what a server would say of one node of a tree, read as a client reads a device's answer (a `RemoteNode`), so that what is edited of a remote device can be edited of a local tree.
- `oscquery::RemoteNode::hits`: how many values were told for a node (`RemoteTree::setValue` counts each, also one that does not change), so that a signal with no value is seen by its count changing.
- `interaction::OnsetAnalysis` (`pxs/core/interaction/onset_analysis.h`) and `feed::Published<T>` (`pxs/core/feed/published.h`): the audio thread's half of hit detection (a 1024-sample spectrum, the flux of 24 bands per hop, published to any reader without a lock), moved here from pxs-qt with a test (silence makes no flux, a hit lands in its band, a steady tone is no attack, readers see whole values).
- `.clang-format` (the style, checked on the lines a change touches), `.clang-tidy` (bug and waste checks, none left over `src/`), and `tools/coverage.py` (line coverage of the library from a `--coverage` build; CI keeps it at 90 % or more, it is 92 % now). Three new CI jobs: format, clang-tidy, coverage.
- `PresetLibrary::toJson` / `fromJson`: the presets, custom scopes, locks and default fade as one text; tolerant (members of another type are left out, ids made unique, locks on absent ids dropped), within limits, and covered by `fuzz_preset`.
- `pxs/core/tree/preset_library.h`: `PresetLibrary`, the presets of a show as an editor keeps them. Capture a scope of a tree (built-in, or a custom one of the user's own: a name and addresses), add, duplicate, remove, update from the live values, add or take away a parameter, and lock a preset or all of them (a lock takes the editing away, not the recall). Ids that locks hold on to are random and survive a duplicate.
- `pxs-core::sequence` (`pxs/core/sequence/beat_clock.h`, `timing_histogram.h`): the show's musical clock (`BeatClock`: tempo, bar length, tap, external sync, the next
  beat or bar for a quantized step, JSON) and the fixed-bucket duration histogram (`TimingHistogram`) the cue clock reports lateness with. A `BeatClock` told a
  `ChangeFeed` says `/clock` whenever it changes.
- `pxs/core/sequence/document.h`: the cue lists of a show. `Step` (a snapshot or a preset recalled, a timeline driven, another sequence started, or a group), `Sequence`,
  `StepFade` and the shared `TimingProfile`s, all in one `Document` whose JSON (`toJson`, `documentFromJson`; one step alone for the clipboard) is read leniently and
  within limits. The profiles are written and read with the sequences, so there is no order to respect; every sequence has an id, none given twice. `resolved` gives a
  step's fade over its profile's. A `fuzz_sequence` target checks that a document read writes and reads back the same.
- `pxs/core/sequence/sequencer.h`: the sequencer. GO and GO BACK, pre-waits and post-waits (in seconds or beats, quantized to the clock's beat or bar),
  AutoFollow, groups, loops, tracking (a jump first plays what the steps before it leave), sequences that start sequences (a cycle is refused), "load as next",
  the startup step, and the playheads that follow their step through edits. It asks a `Host` for the snapshots, presets and timelines. One thread, no lock and no
  clock of its own: time moves when `advance(seconds)` is called, so the waits are exact to the time given and tests do not sleep. A host's recall may call back
  into it (stop, go, edit, remove). `onActive` tells whoever moves time that something is on its way.
  A `fuzz_sequencer` target drives it with random edits and plays.
- `interaction::referencedHolders` (for a list of interactions and for a `Graph`) and `animation::referencedHolders`: the holders (a device, a layer…)
  that interactions, graph nodes and animation tracks name. A holder that is gone does not take them with it: they stay, write nothing and write again
  when it is back; an application gives this set to what lists its devices so that one it uses stays known while it is away.

### Fixed
- `App::load` ends every fade and delay running (`PresetPlayback::clear`), also on an address the project does not hold: only the addresses the project holds were stopped, and the others went on fading in the new project. A project that is refused changes nothing.
- A preset recalled at once (`App::recall` without a fade, `App::load`) stops the fade or delay running on the addresses it replaces (`PresetPlayback::replace`), and only those: the fade went on and took the value back. `PresetPlayback::start` no longer cancels what runs on a locked or unknown address it does not replace.
- `PresetPlayback::advance` survives a write that calls back into the playback (an observer that recalls a preset, starts or clears the fades): the jobs were erased through an iterator that the callback could invalidate.
- `device::Registry::fromJson` is all or nothing: a collection of the wrong type, a device or endpoint that cannot be read, an `ids` that is not a map of positive numbers, or the same id for a device and an endpoint is refused, and the registry is left as it was (it kept going, and dropped what it did not understand). What was found on the network stays, and the patches of a found device follow the new ids of its endpoints (they kept the old ones, and could point to another endpoint).
- `Registry::put` never gives a device the id of an endpoint, or an endpoint the id of a device: it takes the id of its key.

### Changed
- `app::App`'s frame timer runs only while something moves (an animation plays, a preset fades): an application at rest has no timer due, so a
  host that sleeps on `nextDueMs()` sleeps until a packet or a timer of its own, instead of waking at `frameRate` for nothing.
  `animation::Registry::playing()` and `onActivity()` tell a host that steps the registry itself when to start and stop.

### Breaking
- `timecode::Decoder::setRateHint()` is gone: it set a rate that nothing read (the rate is the one measured). `app::App::text()` takes its value by reference.
- **`app::App` keeps its presets in a `tree::PresetLibrary`** (`library()`): they are ordered (`presets()` lists them in the order stored, no longer sorted), `store()` returns false for a locked preset and keeps the id and the fade of the one it replaces, `forget()` refuses a locked one. The project file is version 2: `presets` is the library's JSON (an array of presets with scopes and locks), not an object of presets by name; version 1 files are refused.
- `animation::Track::interpolate` (a bool) is `Track::mode`: `Mode::Interpolated`, `Mode::Steps` (the value of the last key reached, for a number, a
  colour or an axis) or `Mode::Events` (each key applied once; what `interpolate = false` was). The JSON is unchanged: `"interpolate": false` is steps,
  with `"hold": false` it is events, for a number, a colour and each axis of a point alike. An oscillator writes its wave whatever its mode.
- What the application asks of `interaction::Runner` or `animation::Registry` from a callback of a step (a value written reaches its own
  code) is no longer refused: it is answered with what is known at once (an id for an add; whether the id or the address exists for a set or
  a remove; whether a document, a graph or an animation is valid) and **made when the step ends, in the order asked** (`feed/deferred.h`).
  `Runner::busy()` is gone, `setInteractions`, `reset` and `invalidateOutputs` return `void`, and the C interface never answers
  `PXS_ERR_REFUSED` for `_set`, `_remove`, `_load`, `_set_graph` or `_reset`. What the reading calls show is the list as it is: the change is
  not there until the step is over. `animation::Registry` holds its animations by value (no `shared_ptr`, no copy of the playing ones in each
  step).
- An mDNS query from outside every interface's subnet is no longer answered, and a response from outside is no longer believed (RFC 6762
  section 11): `mdns::onLink()`.
- The test `interaction_compat` and its fixture `interaction_document_qt.json` are `interaction_document` and `interaction_document.json`.
- A `Tree` used from a thread other than its owner's now stops the program with a message in every build (it was an `assert`, gone in Release,
  and the race then silent). `Tree::requireOwner()` is the check.
- OSCQuery lives in one place. `tree/oscquery.h`, `tree/oscquery_server.h` and `tree/remote.h` moved to `oscquery/description.h`, `oscquery/answer.h`
  and `oscquery/remote.h`, their symbols from `core::tree` to `core::oscquery` (`describeJson`, `attributeJson`, `valueJson`, `valuesJson`,
  `answerRequest`, `splitTarget`, `originAllowed`, `parseCommand`, `RemoteTree`, `RemoteNode`, `valueAnswer`, `remoteNodeJson`,
  `isMomentaryAction`, `HttpAnswer`, `defaultExtensionsJson`; `OscQueryAttribute` and `oscQueryAttributes()` are now `Attribute` and `attributes()`), and into the `pxs-core::oscquery`
  target, which now also links `pxs-core::tree`; `pxs-core::tree_osc` keeps the OSC dispatch and `osc_bridge.h`.
- pxs-core is C++20 (`cxx_std_20` is a public compile feature of every module): a consumer that sets C++17 is raised to 20 by linking it.
- `animation::Player::filterKey` and `signal` take a `Player::Key` (holder, animation, track, part) instead of a string.
- `pxs/core/tree/tree.h`, the compatibility umbrella, is gone: include `tree/model.h` (Tree, Node), `tree/parameter.h` (Parameter, ParamInfo) and
  `osc/codec.h` for what you use. Public headers no longer name any application or toolkit.

### Added
- `pxs-core::app` (`app/app.h`, `examples/lights.cpp`): `app::App`, an application in a few lines. It declares parameters, actions and animations, keeps
  presets, saves and opens a project, serves the lot over OSC and OSCQuery and runs one frame loop. The same application on the pieces is
  `examples/lights_lowlevel.cpp` (61 lines against 17). For an application with a toolkit's loop, `start()`, `pump(0)` and `shutdown()` replace `run()`;
  the host sleeps on what the core says (`App::waitingOn()`: the sockets, `App::nextDueMs()`: the next frame or timer, `App::onChange()`) and
  never polls, so an idle application costs about one wake-up per frame. `net::Loop` gains `interest()`, `nextDueMs()` and `onChange()` for it.
- `net::ServiceOptions::bindAddress`, `extensionsJson` and `moreJson`: the interface the service listens on, and the EXTENSIONS and extra members of HOST_INFO, for an
  application that had them on a toolkit's own server (an address that is not IPv4 fails to start, it does not fall back).
- `interaction_step_bench` (`bench/`, target `interaction_step_bench`): the time and the heap allocations of a `Runner::step` frame.
- `deferred_test`: the order, the nesting and what an exception does to a `Deferred`.
- `feed/deferred.h`: `Deferred`, the one way the structures a pass walks take the changes asked meanwhile: kept, made in order when the
  outermost pass ends. `interaction::Runner` and `animation::Registry` use it, in place of a refusing flag and of a copy of what plays.
- `interaction_property_test`: random documents and events (`PXS_PROPERTY_SEEDS`, 80 by default) checked for determinism, a lossless
  `load`/`toJson` round trip, and finite writes held in their declared range.
- Sound cards (`pxs-core::audio`, `PXS_CORE_BUILD_AUDIO`, off by default; from pxs-av): `devices`, `openInput`, `openOutput` and `Ring`,
  through `third_party/miniaudio`. `StreamOptions::channels` may be 0 (the device's own), and callbacks get the channel count.
- Timecode (`pxs-core::timecode`, from pxs-qt): `Timecode` and its rates (drop frame), LTC and MTC both ways, `MtcSender`, `TcClock` (made here
  or following what comes in) and `TimecodeRouter`, whose MIDI ports and audio devices are given by the application.
- mDNS / DNS-SD (`pxs-core::mdns`): the packets, `Responder` and `Browser`.
- OSCQuery without its sockets (`pxs-core::oscquery`): `ServerConnection` (HTTP, WebSocket LISTEN), `PathChanges`, subscription sampling,
  feedback destinations; HOST_INFO, writes, values, polling and HTTP answers for a client. `websocket`: the client's side (`encodeMasked`,
  `decodeFromServer`, `makeKey`). `tree`: `valueAnswer`.
- `pxs-core::net` (`PXS_CORE_BUILD_NET`, on by default; macOS, Linux, Windows): an event loop, `OscService`, `OscQueryClient`, `Announcer` and `Discovery`, and the
  `pxs-headless` program: pxs-core does its own networking.
- Devices: patching and routing, decided once. `device/store.h`: `Directory` (what can be read of the devices and endpoints) and `Store` (what can be
  changed), which the platform implements over its transport; `RegistryStore` implements it over a plain `Registry`.
  `device/patching.h`: the connections of a device handled for the user (`connect`, `relink`, `disconnect`, `moveAll`, `removeDevice`,
  `retargetAudio`): the endpoint a connection needs is taken or made, and one nothing uses any more goes (audio endpoints stay); `freeOscPort`,
  `freeMidiPort`. `device/routing.h`: `route` says where a value for a device goes (every endpoint it is patched on in that direction, unless
  it is muted: its kind, or the kind of the endpoint), `Mute`, and `SoundingNotes`, which ends the MIDI notes a muted or lost port left sounding.
- Animations (`pxs/core/animation/animation.h`, module `pxs-core::animation`): numbers drawn over time and written into an
  application's parameters. The model (`Track`, `Animation`: keys or an oscillator, colours and points, typed filters from
  `interaction::Stage`, the transport of `timeline.h`), its JSON (`toJson`, `animationFromJson`, and the snapshot that keeps the
  transport), and the `Player` with its `Sink`. A track is interpolated or not (`Track::interpolate`): one that is not applies each key
  once, as the playhead reaches it, with its typed arguments. Bounded (`kMaxTracks`, `kMaxKeys`, `kMaxArguments`), with a fuzz target.
- `animation::Registry` (`animation/registry.h`): the animation of each parameter of a tree, stepped with the application's clock, saved as
  JSON, and `animation::TreeSink`, which writes into a tree. The order of who writes (a fade waits, the animation, then an interaction) is
  documented there.
- Presets carry animations: `Preset::animations` (address -> JSON) and `Preset::rewind` (the addresses whose animation starts again from its
  start when recalled; the others go on). `capture` and `recall` take an optional `tree::AnimationStore` (the registry); without one they
  behave as before. `PresetPlayback::drives(path)` says that a fade runs on an address.

### Changed
- `Runner::step` allocates nothing in a steady frame: the addresses under a target (a point's axes, a colour's channels) are made once, and a
  whole colour's channels run through `Processor::stepChannel` instead of a copy of the interaction each frame. `interaction_step_bench`
  (300 interactions, long addresses): 600 allocations a frame (point and colour mappings still) and 843 (sources moving) became 0.
- The C interface is built from one file per module (`src/c/`) instead of the single 1 079-line `c_api.cpp`. Same 82 exported functions, same ABI.
- Internal: the readers of a JSON member (`text`, `boolean`, `number`, `integer`, `arrayOf`…) existed twice, in the interactions' and the animations' JSON; they are
  one header, `json_read.h`. No behaviour change.

### Fixed
- Security: a controls `Hub` with no PIN accepted the WebSocket of any page whose `Origin` matched `Host`, so a page on a name pointed at this machine (DNS rebinding) could drive the controls. With no PIN the host must now be an address, a one-word name, `.local` or `.localhost`; reaching a hub by another name (`show.lan`) takes a PIN.
- Security: `oscquery::originAllowed` took any host name beginning with `127.` (such as `127.0.0.1.example.com`) for the loopback, so a web page on such a domain could open the WebSocket and write to the tree. Only an address written in full (`127.a.b.c`) is one now.
- `feed::Published::read` could return a value and then, on the next read, the one before it: a reader holding an index from before the writer recycled that slot read the next value before it was published. It now checks that the slot it pinned is still the published one (found by a test of readers against one producer: about 1 000 backward reads per 200 000 publications before, none after).
- `pxs_tree_free` and `pxs_interactions_free` called from a callback of the object (a parameter's setter, an action, a host's write) freed it
  under the running call: it is now released when that call returns (`capi::Call`).
- `interaction::Runner` wrote the chain's result as it was, outside the range the target declared (a filter can overshoot, `-0.03` for 0..1) and
  left the clamp to the host: the number is held in the range, by the runner, before it is written. A point's X and Y stay in raw XY units.
- `patching::osc()` wrapped a port outside 1 to 65535 into another port (70000 became 4464) and named it with the original: it is now port 0,
  which `Endpoint::validate()` refuses.
- Dart: `PxsInteractions.dispose()` and `PxsTree.dispose()` called from inside a host callback or a handler freed the native object under the
  call that was running (use after free, found with ASan). The release now waits for the outermost call to return.
- A host that removed an interaction (or loaded a document) from the callback of a write the runner was making freed what the step was
  reading (use after free). The runner and the registry now make the changes asked meanwhile when the step ends.
- `animation::Registry::step` read an animation the application had removed from the callback of its own write (use after free): the registry
  holds the animations it is writing alive for the step.
- Reading a show file with many devices took time past the square of its size (80 000 devices, a 3 MB file, over a minute): `device::Registry` keeps its ids
  in a lookup both ways. It is now linear (0.4 s for the same file).
- C interface: declaring a node, parameter, action or signal at `"/"` (or any address with no name) turned the root of the tree into a value; it is
  now `PXS_ERR_ARGUMENT`, as is an `access` outside 0 to 3.
- `Transport::control` ignores a seek or a speed that is not a number (NaN stayed in the clock for good).
- A number too big for the integer it is read as (a device in a file, the ACCESS of an OSCQuery answer) is the default, not an undefined cast.
- mDNS `Responder`: legacy unicast answers (a query from a port other than 5353, whose source may be spoofed) are at least `kLegacyIntervalMs` apart; they could reflect a flood
  of small queries as larger answers. `Responder::asks` says whether a packet concerns the host: `Announcer` looked up the network interfaces for every datagram on the group.
- `Tree`: a handler that declared its own path again (`addAction`, `addSignal`) destroyed the closure it was running in. The replaced handler is kept until the outermost write returns.
- `dmx::decode` reset its output frame before reading the packet; a refused packet now leaves the frame as it was (all or nothing, design rule 2).
- `OscQueryClient`: each poll tick asked a device again for every followed value, and an unanswered request lives 5 s, so a device that stopped answering
  collected a socket per value per tick (a few dozen values reach the limit of open files). A value is not asked again while its request is in flight.
- `HttpResponse`: a chunked answer was read again from its start at every packet (quadratic): a 7 MiB answer kept the loop busy for 1 to 5 s (tens of
  seconds under a sanitizer). Each chunk is decoded once.
- `Tree::apply` with a wildcard listed the nodes first and wrote them one by one: a handler that removed one of them left a dangling pointer. The paths are listed first.
- `Tree`: a handler that removed its own node (or cleared the tree) while a write ran left the write reading a freed node, and the handler itself running in
  a destroyed closure. A node removed during a write is kept until the outermost write returns, and a node that is gone is not told.
- `OscService`: a WebSocket peer that pings and never reads queued its pongs without limit. A client whose output is already past `kMaxBacklog` is dropped
  when a reply is due (what is streamed to it was already skipped); a message with nothing to answer does not drop it.
- A JSON text nested a few hundred thousand levels deep (a device's answer to GET /, a HOST_INFO, a WebSocket command, a preset, a device) overflowed the stack of the
  process: copying and walking a value recurse. Every reader of a text from outside now refuses a nesting past 64 (`json_bounded.h`; it was only done for the
  interactions and animations), as it does a text that is not JSON. A new fuzz target, `remote`, covers the client's side.

## 0.26.0

### Added
- Parameters can describe a logarithmic display scale independently of their unit and fade ramp. `DisplayRange` converts between the declared value and the position in a control.

## 0.25.0

### Added
- Interactions: a `Device` source (`Source::Device`): the value of a device parameter, named by the device's id (`holder`) and the
  parameter's path (`address`). `Runner::invalidateOutputs(prefix)` and `Runner::remapControlEvents(remap)`.
- MIDI devices: a fine address is a 14-bit control change, on controller 0..31 (coarse) and controller + 32 (fine). Its message holds the two
  three-byte messages, coarse then fine.

### Changed
- Breaking: `kSourceCount` is 6, and the C interface and the Dart bindings follow.

## 0.24.0

### Added
- Virtual MIDI endpoints: an endpoint whose `midiPort` is `kVirtualMidiPort` (`@virtual`) is the application's own pair of ports, which
  the platform makes for others to see. `Endpoint::isVirtual()`, and `virtualPortName(endpoint, direction)` gives each port's name: the
  endpoint's name followed by ` In` or ` Out`. A virtual endpoint needs a name.

### Changed
- The key of a virtual MIDI endpoint is `midi:@virtual:<name>`: two virtual endpoints are two endpoints. A saved endpoint keeps its id.

## 0.23.0

### Added
- Interactions (`pxs-core::interaction`): a value driven by a key, MIDI, OSC, the sound or another value of the application, through shared
  filters, then to one target or, through the graph, to several. The model, its JSON (the format of NyxMap's projects, bounded by named
  limits), the hit detector of an Audio source, the graph, and the runner stepped each frame against a host the application gives.
- The C interface's `pxs_interactions_*` (a host of callbacks that starts with its size), and `PxsInteractions` / `InteractionHost` in Dart.
  The C interface's version does not change: it grows by adding.

## 0.22.0

### Changed
- Breaking: timeline event keys carry typed arguments. `Key` gains `args` (a list of `Value`); an event key sends them as typed OSC and
  OSCQuery arguments, and a key with no `args` sends its number, as before.

## 0.21.0

### Changed
- Breaking: the direction is a property of the patch, not of the endpoint. A MIDI port is one endpoint with an input and an output; an OSC
  socket sends and receives. `Patch` gains `direction` (in or out) and `channel` (an audio channel, from 1).
- Breaking: two kinds are added. `Timecode` is a device kind with no addresses (MTC on a MIDI endpoint, LTC on an audio endpoint). `Audio`
  is an endpoint kind (an audio device by its name, `@default` for the system's).
- Breaking: `defaultEndpoint(kind)` replaces `defaultEndpoint(kind, direction)`.
- One table decides what may be patched: `allowed(device kind, endpoint kind, direction)`. `Registry::patchProblem` reads it.
- Saved endpoints have no `direction`; saved patches have `direction` and `channel`. Files of the previous form are not read.

## 0.20.0

### Changed
- Breaking: the device model is three layers. A `Device` is what an application addresses (OSC addresses, DMX circuits, MIDI
  messages). An `Endpoint` is an IN or OUT point of the transport (OSC or OSCQuery host and port, a MIDI port, a DMX output). A
  `Patch` connects a device to an endpoint, and for DMX gives the universe and the start address. A DMX fixture may be patched on
  several outputs.
- MIDI channels belong to each address, not to the device.
- The registry keeps devices and endpoints under one id space and reports DMX overlaps per output and universe.

### Removed
- Device JSON in the previous form (host, port, universe and start on the device). Files of the previous form are not read.

## 0.18.0

### Added
- A shared device parameter tree that groups complete addresses by their path segments.

## 0.17.0

### Added
- Shared OSCQuery classification of single-tag, writable Nil and Infinitum actions.
- Cross-language test vectors for action discovery and OSC packets.

## 0.16.0

### Added
- Scoped presets with saved timeline definitions and a shared query for editable preset parameters.
- Native MIDI and DMX control ranges and encoding for device output.

## 0.15.0

### Added
- Optional source-tree target `pxs-core::rtmidi` for native MIDI ports. Applications can enable the pinned RtMidi backend with
  `PXS_CORE_BUILD_RTMIDI`; the portable MIDI codec remains available without a native backend.
- Preset timing inheritance, per-parameter overrides and playback with timeline easing.
- OSC device namespace segments derived from device names.

## 0.14.0

### Added
- **`Tree::fireIfChanged`** (`pxs/core/tree/tree.h`): a valued signal fired only when its arguments differ from what it fired last, for
  signals a tick says again and again (a progress, a level) — the OSC output and the observers are not told the same value twice. An
  impulse (type `N`) fires every time, as it should. What was fired last is forgotten when the node is removed, or the tree cleared.
- **Devices** (`pxs/core/device/device.h`, the module `pxs-core::device`): what an application drives, the same in every application, from
  OSCQlock's destinations. A device is an OSCQuery device, a plain OSC receiver, a DMX fixture or a MIDI instrument, with the addresses it
  takes (a path and a range). What a value is on its wire: an OSC message of the address's tag (f, d, i, h, T); DMX on 8 bits, or 16 on two
  channels, coarse then fine, from the fixture's start address in its universe; MIDI control change, note, pitch bend or program change on
  the device's channel. A plain OSC device may declare no address and take any path (MpOsc's destinations). `Registry` keeps an id for
  each device by what it is (kind and name; an OSCQuery device added by hand by its host and port), so that a device found again or read
  from a show file gets the id it had, says whether a value differs from the last one sent there, and saves the devices made by hand with
  every id as JSON. The sockets, the DMX outputs, the MIDI ports and the discovery stay the platform's (pxs-qt). Not yet in the C interface.
- **Physics filter** (`filter::Kind::Physics`, key `physics`, in Smoothing): `pxs-core::physics`'s Mass-Spring as a stage of a chain, in
  0..1, with Friction, Attraction, Tension and Bounce. The value holds it (the spring pulls it with Attraction) while values come
  (`kPhysicsQuiet`, a quarter of a second); when the source goes quiet it is let go: thrown on by its speed, pulled back to where the
  value was by Tension, bouncing on 0 and 1. Interpolate is Weighted Average. `kKindCount` is 19; `pxs-core::filter` links
  `pxs-core::physics`.

## 0.13.0

### Added
- **Filters** (`pxs/core/filter/filter.h`, the module `pxs-core::filter`): a value through a chain of stages, frame by frame, each on or off.
  The 18 filters of NyxMap's interactions (Average, Weighted Average, Attack Release, Damper; Curve, Math, Clamp, Steps, Remap, Threshold;
  Delay, Hold, Debounce, Auto Return, Speed; Toggle, Pulse Detection, Envelope), their settings (names, ranges, defaults), the keys they
  are saved under, their groups and descriptions, the Math operations, and the state each keeps between frames (`Chain`). Moved from
  pxs-qt's `InteractionProcessor`, whose tests and NyxMap's pass unchanged on it; `StageView` lets an application hand its own stages
  over each frame without copying a curve. A Curve filter's keys are `pxs-core::timeline`'s.
- **Physics** (`pxs/core/physics/physics.h`, the module `pxs-core::physics`): a control's numbers moved by the hand, Interpolate and
  Mass-Spring (attraction, tension, friction, the bounce on the ends of the range), with the ranges of the settings. Moved from pxs-qt's
  controls; it takes plain values per number (which control and which range stay the application's).
- **C interface and Dart**: `pxs_filter_*`, `pxs_filter_chain_*`, `pxs_math_op_*`, `pxs_curve_at` and `pxs_physics_*`; `PxsFilters`,
  `PxsFilterChain` (freed by a `NativeFinalizer` when forgotten) and `PxsPhysics` in the Dart package. OSCQontrol's own Dart filters and
  physics gave the same values as these (within 1e-9, every filter and mode, Bézier curves included) before it moved to them. The C
  interface grows by adding (`PXS_C_API_VERSION` stays 1); `bindings.g.dart` is regenerated.

## 0.12.0

### Added
- **Timelines** (`pxs/core/timeline/timeline.h`, the module `pxs-core::timeline`): numbers drawn over time, the logic only. The keys of a
  curve and the way each goes to the next (six easings, a hold, a Bézier with its handles), colour curves, a first key that starts from the
  value the number has, the oscillators (sine, triangle, saw, square, random, smooth random, drawn from a seed), and the transport (one
  pass of a duration, once, in a loop or back and forth, a number of passes, a speed, a loop mode changed while it plays, and what play, pause, stop, rewind, seek do to it). From NyxMap's
  timelines, checked against them value for value (3 million values, bit for bit) before it moved. What a timeline drives, how it is saved
  and how it is edited stay with the application (pxs-qt has the Qt face and the editor).

## 0.11.0

### Changed (breaking)
- **A value can hold nodes.** `Node::isContainer()` is now "has no value of its own" (no type and no access), and `kind()` follows
  it. A node with a type that also holds listed children (`/layer/1/color/tint` and `/layer/1/color/tint/enable`) is a
  parameter, not a container: it keeps its VALUE, is a preset member, and tells its listeners; its OSCQuery answer has both
  TYPE and CONTENTS. New: `Node::hasValue()`. Before, any node with listed children answered as a container.

### Added
- **The client side of the tree** (`pxs/core/tree/remote.h`: `RemoteTree`, `RemoteNode`, `remoteNodeJson`): what an OSCQuery device answers to `GET /`, read as a tree with the
  same rule as the server's (a node with a type or an access has a value, whether it holds nodes or not), as `ParamInfo` for a node of one
  argument, and `DEFAULT_VALUE` as the reset (nothing is guessed from `VALUE`). Written once for the Qt applications and the Flutter ones; no sockets in it.
- **C interface and Dart**: `pxs_remote_*` (`new`, `free`, `load`, `set_value`, `node`, `signature`, `leaves`) and `PxsRemoteNode` / `PxsRemoteParam` / `PxsRemoteTree` in the Dart package: the client tree
  for the Flutter applications, with the same rule. The C interface grows by adding (`PXS_C_API_VERSION` stays 1); `bindings.g.dart` is regenerated.
- **`pxs_tree_add_node`** and `PxsTree.addNode`: a node declared by hand, of any arguments (a point `ff`, a colour `fff`, a text with its keys), with a range per argument, a default,
  a unit, and the way to read and write its values; it may hold other nodes. The C interface grows by adding.
- `Tree::check()`: what every application's tree must have, in one place. A parameter has its TYPE and ACCESS, a readable one its
  VALUE, a numeric one its RANGE, a writable numeric one its DEFAULT_VALUE. There is no reset address: a client resets a
  parameter by writing its DEFAULT_VALUE (`Tree::reset` does the same in the application). For an application's tests.
- `oscQueryAttributes()`: every attribute of OSCQuery and whether pxs serves it. `CRITICAL`, `HTML` and `OVERLOADS` are declared
  on `Node` (`critical`, `html`, `overloads`) and marked not served: implement each when an application needs it.

## 0.10.0

### Changed (breaking)
- **Attached methods** (`Node::attached`): a method of a node (a parameter's reset, for one) is reached by its address like any
  node, but is not listed in its parent's CONTENTS and does not make a parameter a container. The parameter keeps its VALUE,
  is still a preset member, and still tells its listeners when it changes. Before, a parameter with a `reset` child answered
  as a folder. What OSCQuery answers for such a node changes: its CONTENTS no longer lists the reset.

## 0.9.1

### Added
- **The Dart package** (`dart/`, `pxs_core`): bindings generated by ffigen from the C interface (committed; CI regenerates them and fails if they differ
  from the header) and wrappers that free what they hold: `Pxs.open`, `Osc`, `PxsTree` (parameters, actions and signals with Dart callbacks
  through `NativeCallable.isolateLocal`, OSC in and out, OSCQuery answers, presets, locks), `Dmx`, `Midi`, `WebSocket`. 15 tests run against the
  real `libpxs_c` (CI on Linux and macOS); `dart analyze --fatal-infos` is clean.

## 0.9.0

### Added
- **The C interface** (`pxs/c/pxs.h`, `pxs-core::c`, and `libpxs_c` with `-DPXS_CORE_BUILD_SHARED_C=ON`): 30 functions for a program that is not C++ (a Flutter
  application through `dart:ffi`): the OSC codec, the address space (parameters, actions, signals, OSC applied to it, the feedback as OSC
  packets, what an OSCQuery client is told, locks), presets, DMX frames, MIDI messages, the WebSocket accept key. Plain structs, status codes,
  no exception across the boundary, ownership written down (`docs/c-api.md`, `docs/ffigen.yaml`). Tested from C++ and from a C99 program with the
  header's warnings on; the shared library exports only the `pxs_*` functions (checked in CI on Linux, macOS and Windows) and is loaded by a C
  program as `dart:ffi` loads it.

## 0.8.0

### Added
- `pxs/core/tree/oscquery_server.h`: what an OSCQuery server answers to an HTTP request, without the HTTP: `answerRequest(tree, info,
  method, target)` -> status and JSON body (200 / 204 / 400 / 404 / 405, as the Qt server did), `splitTarget`, `originAllowed` (which page
  may open a WebSocket: none, localhost, loopback, or an address of this machine), `parseCommand` (the LISTEN / IGNORE of a WebSocket text
  message). The server (QTcpServer, `dart:io`'s HttpServer, a socket of its own) reads the request and writes the answer.
- Compared with `QUrl` (the parser the Qt server used) on 400k random targets: the same path and query for every origin-form target (starting
  with one `/`) except these, which differ on purpose: a non-ASCII query is not upper-cased (attribute names are ASCII), a `%2F` or `%23` in a
  path is decoded (QUrl keeps them encoded), a malformed `%` leaves the other escapes decoded (QUrl leaves the whole component encoded), a
  target that starts with `//` or a scheme is read as a path (QUrl reads an authority, or calls it invalid: 400).
- Fuzz target: arbitrary request targets.

## 0.7.0

### Added
- `ArgRange::items`: the range of an array in the type tags (`"i[ff]i"`) is a nested array of ranges, as OSCQuery writes it (the Qt tree
  allowed it through a free-form JSON range; the portable `ArgRange` could not say it).

## 0.6.0

### Added
- `pxs/core/tree/oscquery.h`: what an OSCQuery client is told about a tree, as JSON text: `describeJson` (FULL_PATH, CONTENTS, ACCESS,
  TYPE, VALUE, RANGE, CLIPMODE, DESCRIPTION, EXTENDED_TYPE, UNIT, DEFAULT_VALUE, TAGS, PXS_LOCKED and the node's own attributes),
  `attributeJson` (?VALUE, ?TYPE…), `valueJson`/`valuesJson` (the table of the OSCQuery proposal by type tag: a colour as #RRGGBBAA,
  arrays as arrays), `hostInfoJson`, `defaultExtensionsJson`. `Node::attributes` (the application's own attributes, each a JSON value
  as text). Keys are in alphabetical order.
- `pxs/core/tree/preset.h`: `Preset`, `capture`, `recall` (a preset by address: values, then actions) and its JSON, read
  tolerantly. `Tree::apply(address, values)` (arguments already as values).
- nlohmann/json 3.11.3 vendored in `third_party/nlohmann` (MIT, checksum recorded in `REUSE.toml` and its README), used inside the library
  only: no public header includes it, a consumer needs nothing of it.
- Checked against the Qt tree like the tree itself: the differential harness now also compares the description of every node, the
  attributes, `HOST_INFO`, the captured preset, the recall counts and the preset read back from its text, on trees that include
  hand-filled nodes of every type tag (r, h, c, m, b, T, [ff]i…) with tags, units, defaults, ranges and attributes: 10.6 million
  comparisons, no difference.
- Fuzz target: arbitrary text as a preset, an attribute and a HOST_INFO member. It found on its first run that the JSON library throws on a
  string that is not valid UTF-8 (an OSC string from the network can be anything): the JSON is now written with U+FFFD in place of invalid
  bytes, and nothing in the library throws. The crashing input is in the seed corpus and a test.

## 0.5.0

### Added
- `pxs-core::tree`: `Parameter`, `ParamInfo`, `Tree`, `Node` and the OSC bridge (`toOsc`, `fromOsc`, `toOscArguments`), moved from
  pxs-qt's `pxs::Tree` / `Parameter` in `std::string` and `Value`: no Qt, no global state (the change feed is an instance given to
  the parameter). A node's range is structured (`ArgRange`: MIN, MAX or VALS) and the locks are lists of addresses; the JSON of
  OSCQuery and of the presets comes with the JSON stage (0.6).
- Checked against the Qt tree it comes from with a differential harness: 3000 random trees (every parameter type, access, limits,
  values, choices, defaults, units, locks) with 40 random operations each (OSC messages with exact and pattern addresses, resets,
  locks, signals, structure changes): every value, write count, flag, range, feed, observer, structure and output notification
  equal over 2.2 million comparisons. The harness will run in pxs-qt's CI until its own tree is replaced.
- Fuzz target: OSC packets applied to a tree with a parameter of every type.

### Changed, against the Qt tree (deliberate; the harness lists them as its "loose" mode)
- An OSC argument that is no number — text that does not read as one, a blob, a Nil — is **refused** by a Float or Int parameter
  (the Qt tree wrote 0 for any text: `QVariant::canConvert<double>` is true for every string).
- A message with **no argument** (or a Nil) no longer selects the **first key** of a Choice parameter; it is refused.
- ±infinity is refused by an Int parameter (the Qt tree wrote an unspecified integer; a Float parameter already refused it).
- A Text parameter given an OSC float writes the shortest text of the float ("-108.8916"), not of its widening to a double
  ("-108.8916015625").
- A Bool written directly with a double follows `!= 0` (0.3 is on; QVariant rounded it to off). Choice keys are matched in lower
  case ASCII (QString lowercased all of Unicode).
- Written values are `Value`s of a given kind: a Float writes a double, an Int an int32, a Bool a bool, a Choice or Text a string.

## 0.4.0

### Added
- `pxs-core::value`: `Value`, the closed set of types of the address space (Nil, bool, int32, int64, float, double, string,
  Vec2, Vec3, Vec4, blob) with explicit, locale-independent conversions: `number()` (text read as a decimal number, "inf" and
  "nan", nothing on overflow or underflow), `truthy()`, `text()` (shortest text that reads back), and `ValueList`. Golden
  vectors for the reading of numbers in text come from Qt 6.12; QVariant's other conversions (an out-of-range double wrapping
  to an int, "0.4" being true) are deliberately not kept. Fuzz target for number reading and printing.

## 0.3.0

### Added
- `pxs-core::midi`: parse and build the channel messages of MIDI (moved from pxs-qt; the same bytes and values for every input
  the old code handled). A value that is not a number is now 0 (it was unspecified).
- `pxs-core::feed`: `ChangeFeed`, the observer of changes (moved from pxs-qt as an instance instead of a global; `ignore`
  still returns only when the callbacks in flight are over). CI runs it under ThreadSanitizer.

### Changed
- **Dual licence**: AGPL-3.0-only **or** a commercial licence from the copyright holder (`LICENSING.md`, `LICENSES/`,
  `REUSE.toml`), checked by `reuse lint` in CI. Contributions come with a licence grant that keeps this possible
  (`CONTRIBUTING.md`). The AGPL option is unchanged.

## 0.2.0

### Added
- `pxs-core::dmx`: Art-Net and sACN frames (moved from pxs-qt, byte for byte).
- `pxs-core::websocket`: RFC 6455 frames and the handshake accept key (moved from pxs-qt; SHA-1 and base64 included, no
  library needed).
- `pxs/core/osc/names.h`: `safeName`, `SegmentNamer`, `uniqueSegments` (moved from pxs-qt; the same output for every name).
- `osc::decode(const uint8_t*, size_t, …)` and `osc::encode(const Message&, Bytes &out)`: no copy of a received packet, and
  a message can be appended to a buffer.
- Named limits (`kMaxPacketBytes`, `kMaxArguments`, `kMaxBundleDepth`, `kMaxMessagesPerPacket`, `kMaxPatternChars`,
  `kMaxSegmentChars`).
- Tests (golden vectors, unit, hostile-input corpus), libFuzzer targets, CI on Linux/macOS/Windows with sanitizers,
  an installable CMake package (`find_package(pxs-core)`), `pxs/core/version.h`.

### Changed
- **OSC address patterns work on Unicode code points**, not UTF-16 units: `?` matches an emoji whole (it matched half of
  one in pxs-qt before). A byte that is not valid UTF-8 is a character of its own, equal to no other byte and to no valid
  character (before, all of them collapsed into U+FFFD and compared equal).
- `osc::decode` is all-or-nothing: a refused packet leaves `out` as it was (it used to keep the messages decoded before
  the error), and the limit on messages counts the ones of the packet, not those already in `out`.
- `osc::Message::types` is bytes, one tag per byte, and `types.size() == args.size()` always holds; a byte that is no
  known tag is an unknown tag (nil). (A non-ASCII tag used to be decoded as UTF-8.)
- WebSocket `decode` is stricter, as RFC 6455 requires: it refuses reserved bits, undefined opcodes and control frames of more
  than 125 bytes, and refuses from the header alone what can never become a valid frame (an unmasked frame no longer
  waits for its payload). Lengths are compared without overflow.
- The CMake targets take their include paths and C++ standard as `PUBLIC` properties and nothing else; warnings and
  sanitizers are `PRIVATE`. A second `add_subdirectory` of pxs-core in the same build is a no-op.

## 0.1.0
- OSC packet codec and address-pattern matching, extracted from pxs.
