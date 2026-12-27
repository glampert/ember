# System Layer (`ember::sys`)

The system layer wraps the platform: kernel primitives, IOP modules, file IO, save storage and
input. Shared code lives in `engine/sys/`, platform code in `engine/ps2/sys/` and
`engine/pc/sys/`. See [overview.md](overview.md).

## 1. Threads and kernel primitives

`engine/sys/thread.hpp` declares the primitives. They are defined once per platform:
`engine/ps2/sys/thread.cpp` uses EE kernel threads and semaphores, and `engine/pc/sys/thread.cpp`
uses `std::thread`, plus a counting semaphore built from `std::mutex` and
`std::condition_variable`. The PS2-only interrupt handlers and alarms are in
`engine/ps2/sys/interrupt.hpp` (D-44).

```cpp
namespace ember::sys {
using ThreadId = u64;  ThreadId current_thread_id();     // nonzero, stable, distinct between live threads

enum class ThreadPriority : u8 { HiresPass, Main, Loader, Network, BackgroundWriter, Save, Idle };   // §1.1

class Semaphore final {            // pinned (the PC mutex cannot move)
public:
    bool init(u32 initial, u32 max, const char* debug_name);
    void shutdown();  bool valid() const;
    void wait();  bool try_wait();
    bool wait_for(u32 microseconds);  // false on timeout (PS2: WaitSemaEx, a T2 alarm)
    void signal();                    // past max is an EMBER_ASSERT
    void signal_from_interrupt();     // PS2: iSignalSema, only in a handler or alarm callback
};
class Mutex final {                // non-recursive: Semaphore(1, 1) on PS2, std::mutex on PC; Debug asserts re-lock and foreign unlock
public:
    bool init(const char* debug_name);  void lock();  bool try_lock();  void unlock();
};
class ScopedLock final { explicit ScopedLock(Mutex&); };

template<typename T> struct ThreadDesc {   // T may be const
    const char* name;
    void (*entry)(T& user);
    T& user;
    std::span<u8> stack;           // 16-byte aligned, >= 4 KiB: a static alignas(16) array or
                                   // mem::alloc(Tag::Core, Align16); ignored on PC
    ThreadPriority priority;       // ignored on PC
};
class Thread final {               // pinned; the destructor joins
public:
    template<typename T> bool start(const ThreadDesc<T>& desc);
    void join();  bool joinable() const;  ThreadId id() const;
    usize stack_headroom() const;  // PS2 tracking builds, after join
};

void sleep_us(u32 microseconds);   // PS2: DelayThread, interrupts on; PC: sleep_for
[[noreturn]] void sleep_forever(); // the fatal halt
}

namespace ember::sys::ps2 {        // PS2 only
enum class Intc : s32 { Gs, Sbus, VblankStart, VblankEnd, Vif0, Vif1, Vu0, Vu1, Ipu, Timer0, Timer1 };
class InterruptHandler final {     // pinned
public:
    template<typename T> bool install(Intc cause, void (*handler)(T& user), T& user);
    void uninstall();  bool installed() const;
};
class Alarm final {                // pinned; ticks are time::now() units (T2 bus clock)
public:
    template<typename T> bool start(u64 ticks, void (*callback)(T& user), T& user, bool periodic);
    void stop();  bool active() const;
};
}
```

- **Typed user data.** The templates keep the typed function pointer as a plain function pointer
  next to a per-`T` invoker, so the platform code is one non-template implementation.
- **Join.** The EE kernel has none. The entry trampoline signals a semaphore when the entry
  returns. `join()` then terminates and deletes the thread: when the joiner outranks the thread,
  the thread is still READY between that signal and its `ExitThread()`, and `DeleteThread()`
  refuses a thread that is not dormant.
- **Stacks.** Threads get `gp = &_gp`. Tracking builds paint the stack with the main stack's
  pattern; `join()` is fatal if the bottom 1 KiB was written, and `stack_headroom()` reports what
  was never touched.
- **Interrupt context.** Handlers and alarm callbacks may only make `i*` calls
  (`signal_from_interrupt()`). They never wait, log or allocate, and read time with
  `time::cycles()`. The INTC trampoline ends with `ExitHandler()`. Alarm callbacks run inside
  ps2sdk's own TIM2 handler, which already does.
- **INTC lines.** `install()` adds a handler after the line's others and enables the line;
  `uninstall()` disables the line with its last handler. An enabled line with no handler is never
  acknowledged and the kernel re-enters for it forever (it froze the program in PCSX2). The
  wrappers count handlers per line, so they must be the engine's only INTC handlers (ember-lint
  `thread-api`).
- **Alarms** use ps2sdk's T2 timer alarms. The shortest period is 0x3999 ticks (about 100 µs). A
  one-shot alarm is freed by ps2sdk once it fires, so `stop()` releases only an alarm that has not
  fired.
- **PC differences.** Threads time-slice, and the stack and priority are ignored. `Thread::start()`
  returns once the thread has recorded its id. `std::thread`, `std::mutex` and
  `std::condition_variable` are plain members of the classes, so `engine/sys/thread.hpp` includes
  their headers on PC (the one ember-lint exception outside `engine/pc/sys/`). Creating a
  semaphore or mutex never allocates; starting a PC thread allocates on the host heap inside
  `std::thread`.
- Worker threads may not log, allocate or touch engine services built for the main thread (the
  heap's owner check, the frame profiler).

### 1.1 Thread priority contract (PS2)

The EE kernel does not time-slice. A thread runs only when every thread of higher priority is
blocked. The table below is therefore part of the engine's contract, not a tuning detail. Lower
kernel numbers run first; ps2sdk's `InitThread` puts `main()` at 1, and its helper thread (which
carries out `iWakeupThread` and friends for interrupt handlers) runs at 0.

| Thread | Kernel priority | Runs when |
|---|---|---|
| Hi-res pass | 0 | woken by the H-blank timer interrupt during hi-res modes |
| Main | 1 | always, except while it sleeps (vsync, `aio` wait, SIF RPC) |
| Loader | 2 | main sleeps (the vsync wait sleeps on a semaphore, never spins) |
| Network / debug link | 3 | main and loader both sleep |
| BackgroundWriter (`sys::Appender`, §1.2) | 4 | main, loader and network all sleep: the log file's and frame log's flushes |
| Save (`sys::save`) | 5 | every thread above sleeps: compression and card commands never delay a read |
| Idle | 127 | nothing else is ready |

`Thread.PriorityContract` checks this in PCSX2, which runs the real kernel: a Loader thread has
not run when `start()` returns, and has run once main sleeps. A HiresPass thread runs inside
`start()`. The minimal renderer's vsync wait sleeps on a semaphore its VBLANK_S handler signals,
with a 100 ms watchdog in Debug.

Other rules carried over:
- Interrupt handlers for the GS (`INTC_GS`) must handle every pending event and toggle the
  interrupt mask on the way out, because the INTC is edge-triggered. Read the mask with
  `GsGetIMR`: `GsPutIMR` returns the new mask, not the old one.
- ps2sdk uses timers T2 and T3. T0 and T1 are free for Ember; T1 is the hi-res H-blank counter.

### 1.2 Buffered output (`engine/sys/appender.hpp`, `ember::sys`, D-54)

Output that must not stall the frame: main copies bytes into a buffer, and one background thread
hands them to the device.

```cpp
class AppendTarget {                     // where the bytes go: a file today, a network link later
    virtual bool begin() = 0;            // main, in Appender::start: create or truncate, connect
    virtual bool write(std::span<const u8> bytes) = 0;  // the BackgroundWriter: one flush
    virtual void end() {}                // main, in Appender::stop
    virtual bool yields_to_loader() const { return true; }
};
struct AppenderConfig { u32 buffer_bytes = 64 * 1024; mem::Tag tag = mem::Tag::Debug; u32 flush_interval_ms = 1000; };
class Appender {                         // main thread; pinned
    explicit Appender(AppendTarget& target);
    bool start(const AppenderConfig& config);   bool started() const;
    bool append(std::span<const u8> bytes);     // a copy; false: dropped (counted)
    std::span<u8> reserve(u32 bytes);  void commit(u32 bytes);   // in-place encoding
    void update();                              // the interval policy
    bool drain(u32 timeout_ms);  void stop();
    bool failed() const;  AppenderStats stats() const;  u64 take_dropped();
};
void update_appenders();                 // game::run, once a frame
bool drain_appenders(u32 timeout_ms);    // the fatal path (the log file's flush)
bool background_writer_busy();           // a flush is being written
```

- **Double buffer.** Two halves (64-byte aligned, the config's tag), allocated by `start`. Main
  fills one; a flush hands it to the writer and main fills the other. One half per appender is in
  flight at most; when both are taken, bytes are dropped and counted (`take_dropped` lets the owner
  write a note), never waited for.
- **Policy** (`detail::decide_flush`, pure): a flush is due when a half is half full or holds bytes
  older than the interval. It starts only when the target does not yield to the loader or no
  `fs::AsyncReader` has a request queued (`fs::loaders_busy()`, §3.4): both go through the IOP's
  file server, which serves one request at a time, and fileXio's EE client holds one lock for a
  whole call. At 7/8 full it starts anyway (counted as forced). So the loader waits behind at most
  one flush, and only one it could not avoid.
- **The BackgroundWriter** (`engine/sys/background_writer.hpp`): one thread for every appender, at
  `ThreadPriority::BackgroundWriter`, with an 8 KiB stack (`Tag::Fs`). The first `start` starts it
  and the last `stop` joins it, so a run that writes nothing has no thread and no buffers. Jobs run
  one after another; each is one `AppendTarget::write` of a whole half, timed for the stats. It
  never logs or allocates: a failed write marks the appender, and main stops writing to it.
- **Fatal paths.** `drain` and the locks it takes have deadlines: a crash report may run while main
  is suspended holding the writer's lock, or on the writer's own thread (then `drain` returns
  false at once).
- **Users:** the log file (core.md §2) and the frame log (core.md §7.3), each through
  `fs::FileTarget` (§3). The keyboard's poll backs off while a flush is written (§5).

## 2. Boot and IOP modules (`ember::sys::boot`, `ember::sys::iop`)

`game::run` and the unit-test runner call `sys::boot(argc, argv)` right after
`mem::enter_main()` (`engine/sys/boot.hpp`, D-46). On the PS2 it picks a boot profile and boots
the IOP with it; on PC it always records `HostFs`, the executable's own file system.

```cpp
namespace ember::sys {
enum class BootProfile : u8 { HostFs, Usb, Hdd, Disc };   // PC: always HostFs
struct LaunchPath {
    BootProfile profile;              // from argv[0]'s device prefix
    bool recognised;                  // false: no device prefix (PCSX2 -gameargs, argc 0)
    FixedString<38> hdd_partition;    // "hdd0:+GAME" from an hdd0:/hdd1: path
    FixedString<128> executable_folder; // "/APPS/GAME": after the last ':', separators normalised
};
bool parse_launch_path(const char* argv0, LaunchPath& out);   // shared, tested on both platforms
bool boot(int argc, char** argv);
const LaunchPath& launch_path();
BootProfile boot_profile();
usize release_boot_data();            // game::run calls it after Game::init
}

namespace ember::sys::iop {           // PS2 only: engine/ps2/sys/iop/module_manager.hpp
enum class ModuleId : u8 { Iomanx, Filexio, Bdm, BdmFatfs, Usbd, UsbmassBd, Dev9, Atad, Hdd, Pfs,
                           Sio2man, Padman, Mcman, Mcserv, Libsd, Count };
enum class ModuleState : u8 { NotTried, Up, Failed };
struct ModuleStatus { ModuleState state; bool was_resident; s32 id; s32 result; u32 start_us; };
class ModuleManager {                 // one instance: iop::module_manager()
public:
    bool boot(BootProfile profile);   // reset (not HostFs), loader patches, the profile's drivers
    bool require(ModuleId id);        // the module and its dependencies, each once
    bool is_loaded(ModuleId id) const;
    const ModuleStatus& status(ModuleId id) const;
    bool is_resident(const char* irx_name) const;   // the IOP's module list (smod), exact name
    u32 resident_count() const;
    usize release_boot_data();        // mem::release_boot_data(); embedded starts end
    void log_report() const;
};
}
```

### 2.1 Choosing the profile

- **The device prefix of argv[0]**, parsed before any reset (the reset drops the launcher's
  mounts): `host:` → HostFs, `mass:`/`massN:` → Usb, `hdd0:`/`hdd1:`/`pfsN:` → Hdd,
  `cdrom0:`/`cdrom:` → Disc. The executable's folder is what follows the last `:` (loaders spell
  the device their own way, and a reset renumbers USB units); the browser form
  `hdd0:/+GAME/dir/x.elf` keeps its partition out of the folder.
- **No device prefix:** PCSX2 passes `host:` and the ELF's absolute path, but with `-gameargs`
  (ember-run's program arguments) argv[0] is the first argument, and some launchers pass no argv.
  The boot then opens `host:`: it answers under PCSX2 and ps2link, and fails at once on a
  console, which boots Usb.
- **`--boot-profile host|usb|hdd|disc`** (scanned from argv[0], like `--frames`) overrides both,
  so PCSX2 can run the console paths. PC ignores it.

### 2.2 Boot sequence (ported from doom3-bfg-ps2 `iop_boot.cpp`)

```
HostFs (PCSX2, ps2link): no reset (it would drop host: and kill ps2link's network)
    SifInitRpc; sbv_patch_enable_lmb + sbv_patch_disable_prefix_check; sbv_patch_fileio
    nothing started: subsystems require() what they need
Usb, Hdd, Disc: SifInitRpc; SifIopReset("", 0) until accepted; SifIopSync; SifInitRpc
    sbv_patch_enable_lmb + sbv_patch_disable_prefix_check (fatal on failure)
    ├─ Disc: nothing more (the ROM's CDVDMAN/CDVDFSV serve the disc; fs reads it, §3.2)
    └─ iomanX → fileXio → fileXioInit
       ├─ Hdd: dev9 → atad → ps2hdd "-o 4 -n 20" → ps2fs "-m 1 -o 16 -n 40"; a failure falls through to USB
       ├─ Usb (or an Hdd boot whose drivers failed): bdm → bdmfs_fatfs → usbd → usbmass_bd
       └─ fileXio buffer 16 → 64 KiB
then on demand: rom0:SIO2MAN/PADMAN, rom0:MCMAN/MCSERV, libsd (embedded when a game asks)
```

- **USB on an HDD boot is optional.** An HDD boot whose drivers start leaves the USB drivers
  embedded but stopped; a subsystem that wants `mass:` too (a log or capture stick) requires
  `BdmFatfs` and `UsbmassBd` during init, before the boot data is released.

- **The boundary with fs.** The manager only starts drivers. Waiting for a `massN:` unit to
  mount, searching HDD partitions, mounting `pfs0:` and finding the game's data root are fs's
  (§3.2), which reads `launch_path()`.
- **Embedded modules.** Every game and test executable embeds the storage set
  (`EMBER_BOOT_IRX_MODULES`, about 190 KB) in `.bootdata` (build.md). The symbols are weak, so a
  module a game leaves out has an empty image and fails to start with a message.
  `release_boot_data()` hands the memory to the heap after `Game::init`, so subsystems that start
  embedded modules in `init` still can.
- **Start checks.** A buffer start fails on a negative id, a negative result or result 1
  (NO_RESIDENT_END: the module unloaded itself, though the id is positive). A ROM start fails on
  a negative id or result 1. If `sbv_patch_enable_lmb` answered 1 (a LOADFILE it did not patch),
  the next buffer start is also checked against the IOP's module list.
- **Resident modules.** On an IOP that was not reset, a module already running (by IRX_ID name,
  or iomanX by its export library) counts as started and is not loaded again: a second ROM
  SIO2MAN must never load.
- **Report.** `log_report()` logs the profile, the reset time, each module's id, result and
  start time, the fileXio buffer, the module count and the largest free IOP block.
- Loose-file modules (`<root>/irx/*.irx`: ps2kbd, the network stack) arrive with fs, which gives
  the reader and the root. ember_audio arrives in M7.

Rules:
- **Always reset the IOP on console boots.** A launcher's leftover modules (e.g. `usbhdfsd`)
  froze runs in quake2-ps2.
- ROM SIO2MAN/PADMAN ⇒ ROM MCMAN/MCSERV. ps2sdk's own `mcman` needs ps2sdk's `sio2man`, so
  the two families cannot be mixed. Each ROM module loads once.
- **Never** LOADFILE an IRX straight off `mass:`; that overflowed a 2 KB IOP stack. The EE
  reads the file and calls `SifExecModuleBuffer`.
- Nothing else resets the IOP, loads modules or patches the loader (ember-lint `iop-api`).
- A launcher can leave a pad port open that keeps DMAing into EE memory. Pad init closes both
  ports first.

### 2.3 The command line (`ember::sys::cmdline`)

`game::run` and the unit-test runner save `main`'s arguments with `cmdline::init(argc, argv)`
right after `mem::enter_main()` (`engine/sys/cmdline.hpp`); the queries scan what was saved.
Nothing is copied, so the arguments must outlive the queries (`main`'s do). Every query scans
from argv[0], since PCSX2's `-gameargs` passes the arguments with no program name first, and
when a flag repeats the last one wins.

```cpp
namespace ember::sys::cmdline {
void init(int count, const char* const* values);
int arg_count();                               // 0 before init
const char* const* args();
bool has_flag(const char* flag);               // "--log-file"
const char* flag_value(const char* flag);      // "--data-probe x" gives "x"; null if absent or last
u32 flag_u32(const char* flag, u32 fallback);  // "--frames 120" gives 120
}
```

## 3. File IO (`ember::sys::fs`)

One API covers every device (D-47). `engine/sys/fs.hpp` has the mounts, the data root and
`ReadFile`/`WriteFile`; `engine/sys/fs/async_reader.hpp` has the background loader. The shared code
lives in `engine/sys/fs/`; each platform implements the native layer
(`engine/sys/fs/native.hpp`): fileXio on the PS2 (`engine/ps2/sys/fs/`), `std::FILE` on PC
(`engine/pc/sys/fs/`). Nothing else makes file calls (ember-lint `fs-api`).

```cpp
namespace ember::sys::fs {
enum class Device : u8 { Host, Usb, Hdd, Disc, MemoryCard, Count };   // PC: every device is a directory
enum class Priority : u8 { Critical, High, Normal, Low };
enum class WriteMode : u8 { Truncate, Append };

struct Config { const char* data_probe; const char* user_folder; };
bool init(const Config& config);  // after sys::boot, before Game::init: mounts data/ and user/
void shutdown();

// Engine paths: "<mount prefix><relative>", '/'-separated, components non-empty, printable, and
// never ".", "..", ':' or ''. The longest matching prefix wins.
bool mount(const char* prefix, Device device, const char* device_root); // "data/" -> "mass0:/APPS/G/"
bool unmount(const char* prefix);
bool resolve(const char* path, ResolvedPath& out);  // device, root length, device path (<= 255 chars)
bool exists(const char* path);  bool remove(const char* path);  bool remove_directory(const char* path);
// The same on a ResolvedPath, for threads other than main (the mount table is main's):
bool exists(const ResolvedPath&); bool remove(const ResolvedPath&);
bool directory_exists(const ResolvedPath&); bool make_directory(const ResolvedPath&);

class ReadFile  { bool open(path); bool open(const ResolvedPath&); u32 read(dst, bytes); bool seek(u64); u64 size(); u64 position(); void close(); };
class WriteFile { bool open(path, WriteMode); u32 write(src, bytes); bool flush(); bool close(); };
                  // open makes missing parent folders; close is false when the data may not have persisted

void begin_log_file(const char* file_name); void end_log_file();   // the log file (core.md §2)
class FileTarget : public AppendTarget {   // an Appender's file under user/ (§1.2)
    bool set_path(const char* path);       // main: resolved once, usable after fs::shutdown
};                                         // begin truncates; each flush opens, appends and closes
bool loaders_busy();                       // main: an initialized AsyncReader has a request queued

struct FileId { u16 index; u16 generation; };
struct ReadRequest { FileId file; u64 offset; u32 bytes; void* dest; Priority priority; };
struct Piece { u64 offset; u32 bytes; void* dest; };     // caller's, unchanged, until landed
struct Ticket { u16 slot; u16 sequence; };               // sequence 0: invalid
enum class Status : u8 { Free, Pending, InFlight, Done, Failed };  // Free: released or stale

class AsyncReader {               // loader thread, 32 KiB chunks, re-picks the best request per chunk
public:
    bool init(u32 max_requests, u32 max_files);  void shutdown();
    FileId open(const char* path);  void close(FileId file);  u64 file_size(FileId file) const;
    Ticket submit(const ReadRequest& request);
    Ticket submit_gather(FileId file, std::span<const Piece> pieces, Priority priority);
    Status poll(Ticket ticket) const;  u32 progress(Ticket ticket) const;
    void wait(Ticket ticket);     // sleeps; lets the loader run
    void release(Ticket ticket);  // a Done/Failed slot back
    void cancel(Ticket ticket);   // any state; waits out one chunk at most; then released
    void drain();  bool busy() const;  AsyncReaderStats stats() const;   // init/shutdown register it for loaders_busy()
};
}
```

### 3.1 Devices

| Device | PS2 implementation | Notes |
|---|---|---|
| Host | `host:` through fileXio (ROM FILEIO behind iomanX: PCSX2 HostFs, ps2link) | `sbv_patch_fileio` (HostFs boots): ROM FILEIO's `remove()` also runs `mkdir` |
| Usb | `mass0-9:` via bdm + FatFs, through fileXio | data persists only on close: `flush` closes and reopens |
| Hdd | `pfs0:` via APA/PFS, through fileXio | `flush` is `fileXioSync("pfs0:")`; mounting a large APA chain is slow |
| Disc | `cdrom0:` through the shared `DiscReader` (`engine/sys/fs/disc_reader.hpp`: an ISO9660 index over a sector source) fed by `sceCdRead` (`engine/ps2/sys/fs/cdvd.cpp`); ports quake2-ps2's `cdvd_device` | read-only; no `cdfs.irx` (4 open files, 16 KiB reads) or ROM `cdrom0:` driver; polls `sceCdSync(1)` with 1 ms sleeps, since `sceCdSync(0)` spins, and breaks a read off after 10 s |
| MemoryCard | `mc0:`/`mc1:` (both MEMORY CARD slots) through libmc over the ROM's MCMAN/MCSERV (`engine/ps2/sys/fs/memory_card.cpp`, §3.5); ports quake2-ps2's `memcard` | at most 3 open files; Truncate deletes then creates (no `O_TRUNC`); one mutex holds each command from call to result; polls `mcSync(1)` with 1 ms sleeps, never `mcSync(0)` |

- **fileXio on every profile.** `fs::init` requires `Filexio` and binds it on HostFs boots too, so
  one set of calls serves every device; no newlib or libcglue is in the path. `fileXioClose` and
  `fileXioDclose` return the descriptor's slot on `mass:`/`pfs:` (only negative fails); `host:`
  returns 0, so a HostFs run cannot tell. Append opens write-only and seeks to the end.
- **The disc.** The `DiscReader` indexes the disc at mount from the primary volume descriptor
  (no Joliet or Rock Ridge): paths match without regard to case, with or without `;1`. Up to 32
  files are open at once. Whole sectors at a sector offset go straight into a 64-byte-aligned
  destination; anything else goes through a 32 KiB bounce buffer that keeps its last run, so a
  parser's small sequential reads cost one drive read per 32 KiB. One mutex serializes the drive
  (main and the loader both read). The index (entries and a path pool in one block, and a
  `HashMap` from path to entry, both `Tag::Fs`) is sized by a measuring pass and freed by
  `fs::shutdown`. Only the sector source is PS2 code, so the reader's tests run on both platforms
  over images built in memory.
- **PC** uses `std::FILE`, plus `fseeko`/`_fseeki64`, `mkdir`/`_mkdir`, the executable's path and
  `getenv` for what C does not cover.

- **Memory cards** are not fileXio's either: `mc0:/` and `mc1:/` paths go to libmc, which tells a
  missing card from a missing file. `start_memory_cards()` mounts them as `mc0/` and `mc1/`
  (§3.5); save storage (§4) is what games normally use.

### 3.2 The data root and the standard mounts

`fs::init` mounts two prefixes. `data/` is where `Config::data_probe` (a path under `data/`, from
`game::Config::data_probe`) opens; without a probe it is the executable's folder on the boot
device. `user/` is writable: the data root on the PS2's writable devices; on PC
`<per-user data>/Ember/<user_folder>/` (macOS Application Support, `%APPDATA%`, `$XDG_DATA_HOME`),
made on the first write, or the data root when `user_folder` is null (the test runner). On PC,
`--user-root <folder>` (`fs::Config::user_root`) makes user/ that folder instead: ember-run
passes it to keep a blessing run's output in its run folder, as PCSX2 runs always are. On the
disc `user/` is not mounted: writes under it fail, and the log file turns itself off with one
warning, leaving stdout as the only log (D-48).

The PS2 search follows the boot profile (`sys::boot_profile()`, `sys::launch_path()`), next to the
executable first and then the drive's root (ported from doom3-bfg-ps2's `iop_boot.cpp`):
- **HostFs:** `host:` (the ELF's folder under PCSX2, the host's working folder under ps2link).
- **Usb:** `mass0:`–`mass9:`, polled every 100 ms for up to 10 s: a failed open at startup can
  mean the drive is still mounting.
- **Hdd:** drop a launcher's `pfs0:` mount; mount the launch partition at `pfs0:` and look; then
  every other main PFS partition of `hdd0:`/`hdd1:` (`HDIOC_STATUS == 0`, `APA_TYPE_PFS`, no
  `APA_FLAG_SUB`), all folders before any roots, unmounting misses. With no drive or no data:
  start the USB drivers (`require(BdmFatfs)`, `require(UsbmassBd)`) and search USB.
- **Disc:** start libcdvd once (after checking CDVDFSV, `cdvd_ee_driver`, is resident:
  `sceCdInit` binds forever without it), wait up to 10 s for a disc, set the CD or DVD mode,
  index it, then look at `cdrom0:/<folder>/` and `cdrom0:/`. A disc boot's folder is the root.
- A probe found nowhere is fatal, naming the probe, the launch path, the places searched, the HDD
  state, the disc's state and the mounted USB volumes. Without a probe, a miss leaves `data/` and
  `user/` unmounted and the game runs on (hello-triangle's `--boot-profile disc` with no disc).
- `--data-probe <path>` on the command line replaces the game's probe (game.md), so a drive image
  built by `scripts/make_usb_image.py`, `make_hdd_image.py` or `make_iso.py` proves the search
  with its `ember-probe.txt` marker.

On PC the data root is the executable's folder, else (with a probe) the working folder.

### 3.3 The background loader (`AsyncReader`)

The engine owns one (D-68): `game::run` starts it with `sys::fs::init_async_reader(max_requests,
max_files)` when `game::Config::async_reader.enabled` or assets are on, and stops it after the
game's shutdown; games, the asset manager and `samples/fs-soak` reach it with
`sys::fs::async_reader()`. Tests make readers of their own.

Ported from doom3-bfg-ps2's `aio`. One loader thread per reader at `ThreadPriority::Loader`, a
16 KiB stack and a 32 KiB staging buffer, all allocated by `init` (`Tag::Fs`).
- **Chunks.** A request is read a chunk at a time, each at most 32 KiB and ending on a 32 KiB
  boundary of the file (a FAT cluster and fileXio's 64 KiB IOP buffer take it whole). The loader
  picks the most urgent request again before every chunk: the lowest `Priority`, then the
  earliest submitted. A chunk that continues where the file's last read ended needs no seek.
- **Gathers** read the whole span from the first piece to the last, gaps included, through the
  staging buffer, and copy each piece out; pieces may be anywhere. Plain requests read straight
  into `dest`, which must be 64-byte aligned (asserted) and sized in whole 64-byte units
  (`round_up_64`).
- **Lifecycle.** `submit` returns an invalid ticket when every slot is taken. A finished request
  holds its slot until `release`; `cancel` takes one back in any state, waiting out the chunk in
  flight. `close` asserts no request is pending on the file. `busy()` is what the keyboard poll
  backs off on.
- **Threads.** Slot state changes take a `sys::Mutex`; reads run outside it. Each side sleeps on
  its own semaphore and the other signals it only when it is asleep.

### 3.4 Async loader rules
- The loader thread never allocates, logs, opens or closes files. It only reads into memory it
  was given.
- Destinations are SIF DMA targets: 64-byte aligned and whole 64-byte units. Missing a
  `SyncDCache` corrupted CLUTs on a real console but not in PCSX2.
- Gathered reads matter. Hardware is latency-bound: about 33 ms per read on USB and 12 ms on
  HDD, measured in doom3-bfg-ps2.
- The USB keyboard poll is itself a file read on the IOP. While a loader read is in flight it
  can stall a frame for about 300 ms (§5), so it backs off while the loader is busy.
- `fs::loaders_busy()` asks every initialized reader (they register in `init` and leave in
  `shutdown`, on main), so neither the keyboard nor the Appender (§1.2) needs a pointer to one.
- Writes compete with reads the same way: fileXio's EE client holds one lock for a whole call and
  the IOP's file server takes one request at a time. The Appender starts a flush only while no
  reader has a request queued, unless a half is 7/8 full, so a read waits behind at most one flush.
- `samples/fs-soak` is the soak test: random plain and gathered reads at mixed priorities,
  every byte checked against a pattern file under `user/` (testing.md).

### 3.5 Memory cards (`engine/sys/fs/memory_card.hpp`)

Both MEMORY CARD slots, probed and listed so a game can let the player choose a card (D-49).

```cpp
namespace ember::sys::fs {
enum class MemoryCardPort : u8 { Port0, Port1 };   // MEMORY CARD slots 1 and 2 (no multitap: ROM MCMAN)
enum class MemoryCardState : u8 { NoDriver, NoCard, NotPs2Card, Unformatted, Error, Ready };
struct MemoryCardInfo { MemoryCardPort port; MemoryCardState state; u32 free_bytes; u32 generation; s32 last_result; };

bool start_memory_cards();                          // boot sequence (game::Config::memory_cards); mounts mc0/, mc1/
MemoryCardInfo probe_memory_card(MemoryCardPort);   // blocking: one to four card commands
bool format_memory_card(MemoryCardPort, u32 generation);  // Unformatted cards only, the same card only
void settle_memory_cards();                         // at exit: PCSX2's busy window after a write
u32 memory_card_file_cost(u32 bytes);               // clusters + 1 for the entry; a folder costs 2 KiB
}
```

- **Starting.** Opt-in: `game::Config::memory_cards` starts the ROM's SIO2MAN, MCMAN and MCSERV
  right after `fs::init` (35 ms in PCSX2), checks MCSERV is resident (`mcInit` binds forever
  without it, and must not run late: iop.md), then `mcInit`. A game that never saves loads no
  card drivers.
- **State.** A shared tracker turns `mcGetInfo` answers into a state
  (`engine/sys/fs/memory_card_tracker.hpp`, unit-tested with scripted answers):
  - -1 is a new card: ask again, and a card that never settles is Error, never Ready;
  - -2 is Unformatted, latched until a format (libmc may answer 0 on later probes);
  - -10 and below is no card.
- **Generations.** Every change of card (inserted, pulled, swapped, formatted) bumps the slot's
  generation. Anything that must write to the card the player chose compares it, so a swapped
  card is never written.
- **Exit.** PCSX2 holds a card busy for 300 vsyncs after its last write or erase and asks before
  shutting down; `game::run` (and a test that wrote a card) calls `settle_memory_cards()` before
  "Goodbye", which waits out 6.5 s from the last write.
- **PC** has no cards for games. Tests install virtual cards (`detail::install_virtual_memory_card`):
  folders with a state and a capacity that answer probes as libmc does, enforce three open files
  and run out of space, so the card paths run under ASan.

## 4. Save game storage (`ember::sys::save`)

`engine/sys/save.hpp` (D-49): numbered save slots on a memory card (either slot) or in a folder
(PC, or a PS2 booted from `host:`, USB or HDD; not a disc, which has no `user/`). It runs on
its own thread, so a 1-2 s card save never stalls the game.

```cpp
namespace ember::sys::save {
enum class Slot : u32 {};                                     // Slot{ n }, n < slot_count
struct Target { DeviceKind kind; fs::MemoryCardPort port; u32 generation; };   // from a scan
struct StorageConfig { const char* card_dir; const char* file_root; IconStyle icon_style;
                       const IconGenerator* icon; u32 game_version; u32 slot_count; u32 max_save_bytes; };

class SaveStorage {
public:
    bool init(const StorageConfig&);  void shutdown();      // init allocates and starts nothing
    bool begin_scan();                                      // memory_cards(), file_available()
    bool begin_query(const Target&);                        // slots(): state, size, sequence, label
    bool begin_read(const Target&, Slot, Array<u8>& out);
    bool begin_write(const Target&, Slot, std::span<const u8> data, const char* label,
                     u64 user_stamp = 0, bool allow_in_place = false);
    bool begin_erase(const Target&, Slot);
    bool begin_format(fs::MemoryCardPort, u32 generation);
    bool busy() const;  Result poll();                      // Pending, then the result
    const char* last_error() const;  SpaceInfo space() const;  bool recovered_older() const;
};
}
```

This is a port of quake2-ps2's `src/ps2/save/` (slot archive, memory card and drive devices,
`mc_icon`).
- **Threads.**
  - Main resolves every path, allocates what a request needs (the deflate state, about 164 KB
    on the EE, and an output buffer, both freed by `poll()`), and wakes the save thread.
  - The thread neither allocates nor logs; `poll()` logs the outcome with its time.
  - The thread, its 16 KiB stack, a 16 KiB staging buffer and the inflate state are made by the
    first request, so a game that never saves pays nothing.
  - One request at a time. Data being written stays the caller's until `poll()` is done (Debug
    builds check it did not change).
- **Format.** One payload per slot copy: a 96-byte header (magic `EMBS`, version, sequence, the
  game's version, sizes, CRC-32s of the payload and the raw data, a game stamp, a 31-character
  label, a CRC-32 of the header), then raw deflate, or the raw bytes when deflate would not shrink
  them (`engine/sys/save/slot_archive.hpp`).
- **A/B copies.** Each slot has two files, `slotNN_a.sav` and `slotNN_b.sav`.
  - The newest copy with an intact header wins; sequences compare across their wrap.
  - A write replaces the other copy, then deletes the older one, so a slot holds one copy at rest.
    A failed write deletes its partial copy and keeps the previous save.
  - A read whose newest payload fails its CRC falls back to the older copy (`recovered_older()`).
  - An intact newer copy from another `game_version` makes the slot Incompatible; the read does not
    fall back past it, which would roll the player's progress back.
- **Cards.**
  - Each card request first probes its slot. A card that is not the one the Target names is
    CardChanged, and nothing is written.
  - A write needs room for its new copy besides the slot's current one (plus the folder and the
    icons on the first save). Otherwise it is NoSpace, unless the request allows writing in place
    (old copy first, no backup while writing).
- **Icons.** The card folder gets `icon.sys` (title in Shift-JIS, background, lights) and
  `icon.icn`, built once per run, on main, from the game's `IconGenerator` (a texture of `Rgb555`
  texels and the vertices; the default is a double-sided square). They are written only when the
  card's copy differs, checked once per card. The encoders give the same bytes on both platforms;
  file saves never build them.
- **Notices.** Messages like "Saving, do not remove the memory card" are the game's job;
  `busy()` tells it when to show one.
- **Failure injection.** `fs::detail::set_write_fault` cuts a write after N bytes, optionally
  "sticky" like a pulled card. The unit tests cut every part of a copy (the header, its edges,
  the payload) and read the previous save back; `samples/save-test` does the same on scratch
  cards in PCSX2.
- **Compression** is `engine/compression/` (core.md), miniz's raw deflate at level 3 with
  `TDEFL_LESS_MEMORY`.

## 5. Input (`ember::sys::input`)

`engine/sys/input.hpp` (D-50) includes the pads (`input/pads.hpp`), the keyboard
(`input/keyboard.hpp`) and the keys (`input/keys.hpp`). Each is an object the game creates
only if it wants it, and hands to `game::run` through its input hook (D-53), which updates,
records and plays them back. A game without input loads no IOP driver and links no input code
(`--gc-sections`: hello-triangle has no `padInit`, `PS2KbdInit` or `InputReplay`).

```cpp
namespace ember::sys::input {
enum class PadButton : u8 { Up, Down, Left, Right, Cross, Circle, Square, Triangle,
                            L1, R1, L2, R2, L3, R3, Start, Select, Count };
enum class PadPort : u8 { Port0, Port1 };                 // controller ports 1 and 2, no multitap
struct PadState {
    bool connected, analog, rumble;
    u32 held, pressed, released;                         // a bit per PadButton; edges since the last update
    f32 left_x, left_y, right_x, right_y;                // [-1, 1], dead zone applied; x right, y down (up when inverted)
};
struct PadsConfig { f32 dead_zone = 0.25f; bool invert_y = false; };

class Pads {
public:
    bool init(const PadsConfig& = {});  void shutdown();
    void update();                                       // once a frame, before reading
    bool is_connected(PadPort) const;  const PadState& state(PadPort) const;
    void set_invert_y(bool);  bool invert_y() const;
    void set_rumble(PadPort, bool small_motor, u8 large_motor);   // sent only on a change
};

enum class Key : u8 { A = 0x04, ..., Escape = 0x29, ..., RightGui = 0xE7 };   // USB HID usages
struct KeyEvent { Key key; bool down; };
const char* key_name(Key);  const char* pad_button_name(PadButton);

class Keyboard {
public:
    bool init();  void shutdown();                       // PS2: in Game::init, IRX_MODULES ps2kbd
    void update(bool loader_busy = false);               // fs::loaders_busy() || sys::background_writer_busy()
    std::span<const KeyEvent> events() const;  bool is_held(Key) const;  bool was_pressed(Key) const;
};
}
```

The decoding is shared and unit-tested on both platforms (`engine/sys/input/decode.hpp`): libpad's
active-low buttons, stick bytes, the dead zone (per axis, rescaled to ramp from 0 at its edge),
inverted Y, press/release edges, and glfw's gamepad and key tables.

**Pads (PS2).** Ported from quake2-ps2's `pad.cpp`, for both ports.
- **Driver:** the ROM's SIO2MAN and PADMAN (the family the ROM's MCMAN/MCSERV belong to), found
  resident before `padInit`, which binds forever without them. When a launcher's PADMAN was
  already resident, both ports are closed first: its open ports may still DMA into what is now
  the game's memory.
- **Ports:** both ports open with a 256-byte, 64-byte-aligned static DMA area each, and run a
  state machine each: disconnected → DualShock mode, locked (`padSetMainMode`) → the motors'
  alignment (`padSetActAlign`, after the mode, which resets it) → ready. A digital pad skips to
  ready with buttons only. Unplugging releases everything held and starts over.
- **Reads:** a `padRead` of 0 is a poll with no fresh data, so the last state stands.
- **Rumble:** `padSetActDirect`, sent only when a value changes (each send is a blocking RPC).
- **Thread:** main only, since libpad's RPC calls share one buffer with no lock. The driver stays
  bound for the run, because PADMAN 1.x cannot `padInit` again after `padEnd`.
- **PCSX2:** both ports reach ready as DualShocks with motors ("DS2 Config Finished … AL: On - AB:
  Locked - VS: Normal - VL: Normal").

**USB keyboard (PS2).** Ported from quake2-ps2's `keyboard.cpp`.
- **Opt-in twice:** the game embeds the driver (`IRX_MODULES ps2kbd`) and calls
  `Keyboard::init` in `Game::init`, before `release_boot_data` frees the embedded images.
- **Driver:** usbd (already running on a USB boot, shared with mass storage; started from the
  embedded copy otherwise), then `ps2kbd`, then libkbd in raw, non-blocking mode. There is no
  keyboard on a Disc boot, where a USB loader such as OPL may run its own usbd.
- **Keys:** raw codes are HID usages (modifiers 0xE0-0xE7), with no repeat. Only changes become
  events (at most 32 per update), and held keys are a 256-bit set.
- **Polling:** each poll is a file read on the IOP, which stalled a frame by about 300 ms behind a
  loader read on a console. So the keyboard polls every update while keys are in use (one held,
  or one pressed in the last 10 s), otherwise every 250 ms. It never polls while
  `update(loader_busy)` says a loader is reading or a flush is being written; a skipped poll is
  retried on the next update. `InputReplay` passes `fs::loaders_busy() ||
  sys::background_writer_busy()`, so a game needs no pointer to its reader (D-54).

**PC.**
- **Pads:** glfw's gamepads (joysticks with a mapping from glfw's SDL database). The first two
  connected take the two ports and keep them until they disconnect. Cross/Circle/Square/Triangle
  are A/B/X/Y, L2/R2 are the triggers past halfway, and Select is Back; y keeps pointing down.
  glfw has no rumble.
- **Keyboard:** the window's glfw keys, mapped to HID usages. They arrive through a listener the
  window's key callback forwards to; it is null until a `Keyboard` sets it. Repeats are not keys,
  and Esc still closes the window.

**Recording and playback** (`engine/sys/input/replay.hpp`, D-53).
- **Driven by `game::run`** through `Game::input_hook()` (game.md). A game returns an
  `InputReplay` built over its devices. The hook is a virtual interface whose default does nothing,
  so a game without input links none of it.
- **Recorded:** what the game saw. The pads go in as `PadSnapshot`: connected, analog, rumble, the
  held bits, and the sticks after the dead zone and `invert_y`. An invert toggled during play is
  itself recorded input. The keyboard's events go in too. Edges are rebuilt from consecutive held
  sets (`Pads::replace_state`, `Keyboard::replace_events`).
- **Hashes:** optional, 64-bit per frame, from `Game::state_hash()` (0 is none). Playback checks
  each one and reports the first frame that differs: `input replay: FAIL at frame N`, exit code 1.
  Otherwise it logs `input replay: PASS (N of N frames, M hashes matched)`.
- **`.einp`, version 1, little-endian:**
  - a 32-byte header: magic `make_4cc('E','I','N','P')`, version, flags (pads, keyboard,
    hashes), `Platform`, tick rate, frame count, payload size, payload CRC-32;
  - then delta-coded frames. Each frame is a change mask; for each changed pad, a field mask and
    only those fields (stick floats as bit patterns); the key events; the hash.
  - An idle frame is 1 byte. replay-test's synthetic sessions run to about 23 bytes a frame with a
    hash every frame.
- **Memory:** a recording fills an `Array<u8>` (`mem::Tag::Input`, 256 KiB by default,
  `--record-input-kib`) and is written once when the run ends. A playback reads its file whole.
  Nothing is allocated until a recording or playback starts.
- **Synthetic input:** `--synthetic-input SEED` (`SyntheticInput`) is pad 0 with wandering sticks,
  random buttons and now and then a letter key. The sticks are multiples of 1/1024 stepping by
  1/64, which is exact on every float unit, so a seed gives the same input on PS2 and PC. Tests
  record and replay it without hands.
- **Determinism contract:** gameplay runs on a fixed tick, the RNG is seeded, and smoketests run
  with `assets::Mode::BlockingAtFence` so streaming timing cannot change gameplay. The input
  replays on any platform, but state hashes are per platform: EE and host float rounding differ.
  A recording from the other platform warns that its hashes will not match.
- **Gate:** `samples/replay-test` records 600 synthetic frames, then plays them in a second run
  (`ember-run --stage` brings the file to a PCSX2 run) with every hash matching. A run with
  `--replay-perturb 300` must fail at frame 300.
