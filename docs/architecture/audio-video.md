# Audio and Video

See [overview.md](overview.md) for the layering and [budgets.md](budgets.md) for IOP and SPU2
memory.

## 1. Audio (`ember::audio`): custom IOP server

### 1.1 Why a custom IOP module

Lessons from quake2-ps2 and doom3-bfg-ps2:
- **ps2sdk's `audsrv.irx`** takes over SPU2 core 1 and zeroes core 0's master volume. It plays
  a PCM stream, so mixing and ADPCM decoding were done on the EE, costing EE time every frame.
- **`ps2snd.irx`** is buggy.
- **The EE round trip.** Music decoded on the EE means file reads and SIF transfers through EE
  memory, competing with asset streaming.

`ember_audio.irx` owns both SPU2 cores and plays ADPCM directly on hardware voices. It reads
stream data on the IOP, straight from the device, so music never passes through EE memory.

### 1.2 Architecture

```
EE (audio::AudioSystem)                       IOP (ember_audio.irx, C)                 SPU2
 play/stop/set → command ring (64-B aligned)   RPC thread: apply commands             2×24 voices
 update(): 1 SifCallRpc NOWAIT per frame ────▶ voice allocator (priority, generation) ──▶ KEY ON/OFF, VOL, PITCH
 status block ◀─── SifSetDma each tick ─────── stream thread: reads files ON THE IOP ──▶ stream rings (IRQ signals refill)
                                               bank loader: file → SPU2 RAM (sceSdVoiceTrans)
```

```cpp
namespace ember::audio {
struct VoiceHandle { u16 index; u16 generation; };
struct BankId { u16 index; u16 generation; };
struct StreamId { u8 index; u8 generation; };
struct PlayParams { f32 volume = 1.0f; f32 pitch = 1.0f; f32 pan = 0.0f; u8 priority = 128; bool loop = false; };
struct StreamParams { f32 volume = 1.0f; bool loop = true; u32 loop_start_sample = 0; };

class AudioSystem {
public:
    bool init(const Config& config);                       // starts libsd + ember_audio via iop::ModuleManager
    BankId load_bank(assets::AssetId bank);                // the IOP reads the file and uploads it to SPU2 RAM
    void unload_bank(BankId bank);
    VoiceHandle play(SoundId sound, const PlayParams& params);
    VoiceHandle play_3d(SoundId sound, Vec3 position, const PlayParams& params);
    void set_volume(VoiceHandle voice, f32 volume);
    void set_pitch(VoiceHandle voice, f32 pitch);
    void set_position(VoiceHandle voice, Vec3 position);
    void stop(VoiceHandle voice);
    StreamId open_stream(const char* path, const StreamParams& params);   // music, dialog, movie audio
    void close_stream(StreamId stream);
    void set_listener(const Mat4& listener);               // 3D → per-voice volume/pan computed on the EE
    void update();                                         // packs the frame's commands, one async RPC
    const Status& status() const;                          // last status block from the IOP
};
}
```

### 1.3 EE↔IOP protocol

The protocol header is shared by EE and IOP code and is C-compatible. It lives at
`engine/ps2/audio/protocol.h`.

```c
typedef struct EmberAudioCmd {          /* 16 bytes */
    u8  op;                             /* Play, Stop, SetVolume, SetPitch, SetPan, BankLoad, BankFree,
                                           StreamOpen, StreamClose, StreamSeek, SetReverb, ... */
    u8  voice;
    u16 generation;
    u32 arg0, arg1, arg2;
} EmberAudioCmd;

typedef struct EmberStreamStatus { u32 position_samples; u16 buffered_ms; u8 state; u8 underruns; } EmberStreamStatus;

typedef struct EmberAudioStatus {       /* SifSetDma'd into a 64-B aligned EE buffer every IOP tick */
    u32 frame;
    u32 active_voices[2];               /* bit per voice, per core */
    EmberStreamStatus streams[4];
    u32 errors;
} EmberAudioStatus;
```

- **One RPC per frame.** `update()` sends the frame's command batch with
  `SifCallRpc(..., SIF_RPC_M_NOWAIT)` and never blocks on the IOP. If the previous call has not
  finished, commands accumulate in the ring until the next frame.
- **Voice handles carry a generation**, so commands for a voice that has been stolen are
  ignored on the IOP.
- **3D audio** is computed on the EE (distance attenuation, pan from the listener matrix) and
  sent as plain volume and pan values. The IOP stays simple.

### 1.4 IOP side (`engine/ps2/iop_modules/ember_audio/`)

```
ember_audio/
├── main.c          module entry, thread creation, RPC server registration
├── rpc.c           command decode, status DMA back to the EE
├── voices.c        voice allocation (priority + steal oldest), key on/off, envelopes
├── banks.c         SPU2 RAM allocator (first fit), sceSdVoiceTrans uploads
├── streams.c       stream thread: file reads on the IOP, double-buffered SPU2 rings; the SPU2 IRQ handler only signals this thread (no file IO in the handler)
├── io.c            device abstraction on the IOP (iomanX for host/USB/HDD; cdvd streaming for disc)
└── irx_imports.lst
```

Built by the `iop` sub-build with `cmake/toolchains/ps2-iop.cmake` and embedded with
`ember_embed_irx`. The IOP has 2 MiB of RAM shared with the other modules, so stream buffers
are sized at init.

**SPU2 RAM (2 MiB).** In address order:
1. A system area that stays reserved.
2. Reverb work areas for each core (configurable size; none if reverb is off).
3. Four stream rings, each two halves.
4. The bank heap: everything left.

**Drive contention.** On disc there is one drive, shared between the EE asset loader and IOP
stream reads.
- Streams keep at least about 2 s buffered: stereo ADPCM at 48 kHz is about 55 KB/s, so a
  128 KiB ring holds roughly 2.3 s.
- An IOP-side read scheduler issues stream refills in large reads, so the EE loader keeps most
  of the drive time.
- On disc the IOP uses the cdvd streaming read path, so music and asset reads interleave
  without long seeks.

### 1.5 PC backend

miniaudio provides the device. The same voice, bank and stream model runs in a mixer thread;
banks are decoded to PCM on load and streams are decoded on the fly with the shared ADPCM
decoder.

## 2. Video playback (`ember::video`)

```cpp
namespace ember::video {
class MoviePlayer {
public:
    bool open(assets::AssetId movie);
    void update();                                   // demux, feed the IPU, forward audio to an IOP stream
    renderer::TextureId frame_texture() const;
    bool finished() const;
    void close();
};
}
```

- **Container.** `.emv` interleaves 2048-byte sectors of MPEG-1 video elementary stream and
  ADPCM audio blocks.
- **Video.** The demuxer feeds video to the IPU. ps2sdk's `libmpeg` (IPU, DMAC, scratchpad and
  MMI) is used first; Ember writes its own IPU driver only if profiling shows a need.
- **Audio.** Audio sectors go to an `ember_audio` stream, and A/V sync is driven by the stream
  position in the status block.
- **Output.** Decoded frames are colour-converted by the IPU to RGBA32, or dithered RGB16 in
  16-bit display profiles. They land in `Align64` buffers borrowed from the streaming heap and
  upload to VRAM in strips, shown through `Canvas`.
- **Encoding.** Video is cooked as **MPEG-1**, so the same stream plays with pl_mpeg on PC
  (decision D-10). The IPU's MPEG-1 mode is checked early in milestone M9; if it falls short,
  the fallback is MPEG-2 plus a PC-only transcode.
