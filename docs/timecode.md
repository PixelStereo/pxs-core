# Timecode

`pxs-core::timecode`, in `pxs::core::timecode`.

## Values

`Timecode` is hours, minutes, seconds and frames at a `TcRate`: 24, 25, 29.97 drop frame or 30. It converts to and from a
count of real frames (drop frame skips numbers, not frames) and from text (`parse`, `toString`).

## Wire formats

- **LTC** (`ltc::`): the 80-bit frame, biphase mark audio from an `Encoder`, and a `Decoder` that reads any sample rate and
  either polarity, telling the frame rate from the bit period.
- **MTC** (`mtc::`): quarter frames and full-frame SysEx, built and decoded. `MtcSender` decides which to send as a clock runs,
  holds or jumps.

## The clock

`TcClock` is either made here (`generate(rate, start, run)`, `locate`) or follows what comes in (`follow`, then `received` for
each timecode read). `shown()` is what a screen displays; `sent()` is what the outputs send, nothing while stopped or while the
source is silent. Every member may be called from any thread.

## The outputs

`TimecodeRouter` takes streams (a way to read a clock, and routes) and a patch of MIDI outputs and audio channels. It sends
MTC from a thread of its own and writes LTC in the callbacks of the audio devices. It opens nothing itself: the application
gives two factories, one for MIDI ports (`pxs-core::rtmidi` can back it) and one for audio devices. ATC, the timecode carried
in video, is read by the host as it produces each frame.

The sound cards are `pxs-core::audio` (optional, `PXS_CORE_BUILD_AUDIO`): an application that sends or reads LTC can build its
audio factory on it, or provide its own audio.
