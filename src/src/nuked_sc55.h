#pragma once

// Device of the 88emu engine. A single-model build fixes it at compile time (NUKED_SC55_DEVICE_*, none = SC-88 Pro);
// NUKED_SC55_MULTI builds all 88emu devices into one binary and chooses one at run time (issue #142). Every 88emu build
// compiles the code of all devices; in a single-model build the device checks are constants and the compiler drops the
// code of the other devices, so the output is the same as before.
#if defined(NUKED_SC55_MULTI)
#if !defined(NUKED_SC55_ENGINE_88PRO)
#error NUKED_SC55_MULTI needs NUKED_SC55_ENGINE_88PRO
#endif
#if defined(NUKED_SC55_DEVICE_8850) || defined(NUKED_SC55_DEVICE_88) || defined(NUKED_SC55_DEVICE_8820) || \
    defined(NUKED_SC55_DEVICE_LA) || defined(NUKED_SC55_DEVICE_55E) || defined(NUKED_SC55_DEVICE_88PRO)
#error NUKED_SC55_MULTI chooses the device at run time: no NUKED_SC55_DEVICE_* with it
#endif
#endif
// SC-88 Pro (88emu engine without an SC-8850 / SC-88 device switch)
#if defined(NUKED_SC55_ENGINE_88PRO) && !defined(NUKED_SC55_MULTI) && !defined(NUKED_SC55_DEVICE_8850) && \
    !defined(NUKED_SC55_DEVICE_88) && !defined(NUKED_SC55_DEVICE_8820) && !defined(NUKED_SC55_DEVICE_LA) && \
    !defined(NUKED_SC55_DEVICE_55E)
#define NUKED_SC55_DEVICE_88PRO 1
#endif
// SC-55 on the 88emu core (issue #142, development branch): the SC-55 panel and its SETUP menu, units from
// 88emu's SC-55 board (v1.21, or the SC-55mkII when only its ROM set is there)
#if defined(NUKED_SC55_DEVICE_55E) && !defined(NUKED_SC55_ENGINE_88PRO)
#error NUKED_SC55_DEVICE_55E needs NUKED_SC55_ENGINE_88PRO
#endif
#if !defined(NUKED_SC55_55E_LEVEL_DB)
#define NUKED_SC55_55E_LEVEL_DB 6.0f // 88emu SC-55 at GAIN 0 dB: the level of the Nuked SC-55 plug-ins (e1m1/animus/grabbag: 6.0 dB lower)
#endif
#if !defined(NUKED_SC55_LA_LEVEL_DB)
#define NUKED_SC55_LA_LEVEL_DB 0.0f // level matching of the MT-32 / CM-32L at GAIN 0 dB, see LevelMatchDb()
#endif

#include <array>
#include <string>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <cstdint>
#include <functional>
#include <mutex>
#include <span>
#include <thread>
#include <utility>
#include <filesystem>
#include <memory>
#include <vector>

#include "clap/clap.h"
#include "nuked-sc55/backend/emu.h"
#include "speex/speex_resampler.h"
#include "poly_router.h"
#ifdef NUKED_SC55_ENGINE_88PRO
#include "c_interface.h" // 88emu (Gearmulator, GPLv3)
#endif
#include "state_log.h"
#include "xg_translate.h"

// Simple persistent worker pool: runs fn(0..count-1) in parallel, the
// calling (audio) thread participates. No allocations in Run().
class WorkerPool {
public:
	void Start(int num_threads);
	void Stop();
	void Run(int count, const std::function<void(int)>& fn);
	~WorkerPool() { Stop(); }

private:
	void WorkerLoop();
	void Drain();
	std::vector<std::thread> threads;
	std::mutex m;
	std::condition_variable cv_start, cv_done;
	const std::function<void(int)>* job = nullptr;
	int job_count = 0;
	std::atomic<int> next{0};
	int busy = 0;
	uint64_t generation = 0;
	bool quit = false;
};

class NukedSc55 {
public:
	enum class Model {
		Sc55_v1_00,
		Sc55_v1_10,
		Sc55_v1_20,
		Sc55_v1_21,
		Sc55_v2_00,
		Sc55mk2_v1_01,
#ifdef NUKED_SC55_ENGINE_88PRO
		Sc88Pro,
		Sc8850,
		Sc88,
		Sc8820,
		Mt32, // MT-32 (old / new) and CM-32L, device chosen in the SETUP menu (issue #69)
		Sc55E // SC-55 v1.21 (or SC-55mkII) on the 88emu core (issue #142)
#endif
	};
#ifdef NUKED_SC55_ENGINE_88PRO
	// Device of the 88emu units: fixed in a single-model build, chosen from the model in a multi build
	enum class Dev : uint8_t { Sc88Pro, Sc8850, Sc88, Sc8820, La, Sc55E };
#ifdef NUKED_SC55_MULTI
	Dev D() const { return dev.load(std::memory_order_relaxed); }
#else
	static constexpr Dev D()
	{
#if defined(NUKED_SC55_DEVICE_8850)
		return Dev::Sc8850;
#elif defined(NUKED_SC55_DEVICE_8820)
		return Dev::Sc8820;
#elif defined(NUKED_SC55_DEVICE_88)
		return Dev::Sc88;
#elif defined(NUKED_SC55_DEVICE_LA)
		return Dev::La;
#elif defined(NUKED_SC55_DEVICE_55E)
		return Dev::Sc55E;
#else
		return Dev::Sc88Pro;
#endif
	}
#endif
	bool Is88Pro() const { return D() == Dev::Sc88Pro; }
	bool Is8850() const { return D() == Dev::Sc8850; }
	bool Is88() const { return D() == Dev::Sc88; }
	bool Is8820() const { return D() == Dev::Sc8820; }
	bool IsLa() const { return D() == Dev::La; }
	bool Is55E() const { return D() == Dev::Sc55E; }
	static Dev DevOfModel(Model m);
	// Panel of unit 0 driven through 88emu's switches with edits read back (SC-8850, SC-88, SC-88 Pro, SC-8820)
	bool HasE88Panel() const { return Is8850() || Is88() || Is88Pro() || Is8820(); }
	bool HasPanel55() const { return Is55E(); } // the SC-55 panel (Nuked core: always)
#else
	bool HasPanel55() const { return true; }
#endif

	// Init/shutdown
	NukedSc55(const clap_plugin_t plugin_class, const clap_host_t* host,
	          const Model model);

	const clap_plugin_t* GetPluginClass();

	bool Init(const clap_plugin* plugin_instance);
	void Shutdown();

#ifdef NUKED_SC55_MULTI
	static constexpr bool kMulti = true;
#else
	static constexpr bool kMulti = false;
#endif
#ifdef NUKED_SC55_MULTI
	// --- Multi plug-in (issue #142): the model entries of the "Model" list, lowest first ---
	enum Entry : int { kMt32Old, kMt32New, kCm32l, kSc55, kSc88, kSc88xx, kNumEntries };
	static const char* EntryKey(int entry);      // state key ("mt32_1", "sc55", ...)
	bool EntryAvailable(int entry) const { return entry >= 0 && entry < kNumEntries && entry_have[entry]; }
	const char* EntryName(int entry) const;      // device of the entry as found ("SC-88 Pro" or "SC-88", ...)
	const char* EntryVersion(int entry) const;   // firmware version for MT-32 / CM-32L / SC-55, else ""
	int ActiveEntry() const { return entry_active.load(); }
	int RequestedEntry() const { return entry_request.load(); }
	// Choose a model: the units are created again as that model at the next block (as the SETUP menu "Device" of
	// the MT-32 plug-in); entries without ROMs are ignored. Stored in the state.
	void RequestEntry(int entry);
#endif

	bool Activate(const double sample_rate, const uint32_t min_frame_count,
	              const uint32_t max_frame_count);

	// Processing
	clap_process_status Process(const clap_process_t* process);

	void Flush(const clap_input_events_t* in, const clap_output_events_t* out);

	void PublishFrame(const float left, const float right);

	// State handling
	bool LoadState(const clap_istream_t* stream);
	bool SaveState(const clap_ostream_t* stream);

	const clap_host_t* Host() const { return host; } // the Linux editor asks it for the timer / fd extensions

private:
	std::filesystem::path path = {};
#ifdef NUKED_SC55_ENGINE_88PRO
	double last_sample_rate = 0.0;       // of the last Activate(): a device or model switch activates again
	uint32_t last_max_frames = 0;
#endif
	bool InitModel();                    // the model-dependent part of Init (run again by a model switch)
	void StopUnits();                    // threads stopped, units freed (Shutdown, model switch)
#ifdef NUKED_SC55_MULTI
	bool entry_have[kNumEntries] = {};
	bool entry_cm64 = false;             // the CM-32L entry runs as the CM-64 (CM-32P set present too)
	Model entry_model[kNumEntries] = {}; // the device that runs an entry (SC-88: SC-88 Pro or SC-88, ...)
	bool entry_mk2 = false;              // SC-55 entry: only the mkII set is there
	std::atomic<int> entry_active{-1}, entry_request{-1};
	std::array<std::string, kNumEntries> entry_state; // saved settings of each entry (state string of that model)
	bool entry_keep_saved = false;       // a state was loaded: the switch keeps entry_state of the running model
	mutable std::mutex entry_mx;         // entry_state and the switch (audio thread) vs. state save / load (main thread)
	void ScanEntries();
	void SetEntry(int entry);            // model, device and its defaults (units stopped)
	void SwitchEntry();                  // entry_request -> entry_active (Process() runs it on switch_thread, Activate() directly)
#endif
	// <plug-in file name>.ini next to the plug-in file (issues #142 and #155, read only, never written): the start values
	// of the plug-in (units, gain, map where the model has tone maps). A state saved by the host wins: Init() applies the
	// INI, a state loaded afterwards replaces the values. Sections [<key>] and the start model exist only where the plug-in
	// holds several models or devices: the multi plug-in ("model=", model entries) and the MT-32 plug-in ("device=", its
	// four devices).
	struct IniValues {
		int units = -1, map = -1;
		float gain = 0.0f;
		bool has_gain = false;
	};
#if defined(NUKED_SC55_MULTI)
	static constexpr int kIniSections = kNumEntries;      // mt32_1, mt32_2, cm32l (= cm64), sc55, sc88, sc88xx
#elif defined(NUKED_SC55_DEVICE_LA)
	static constexpr int kIniSections = 4;                // the MT-32 plug-in's devices: mt32_1, mt32_2, cm32l, cm64
#else
	static constexpr int kIniSections = 1;                // no sections: the general values only
#endif
	int ini_model = -1;                                   // "model=" / "device=" (entry / device index), -1 = not set
	std::array<IniValues, kIniSections> ini_entry;        // per section (its own values over the general ones)
	int IniSection(const std::string& name) const;        // section / model name -> index, -1 = unknown
	void ReadIni();
	void ApplyIni(int section);                           // the running model takes the INI values of its section
#ifdef NUKED_SC55_EMBED_ROMS
	// ROM images of the current 88emu device, locations 0..4 (multi build: from the model's set)
	void EmbeddedImages(const uint8_t* rp[5], size_t rn[5]) const;
#endif

	Model model = {};

	clap_plugin_t plugin_class         = {};
	const clap_host_t* host            = nullptr;
	const clap_plugin* plugin_instance = nullptr;

#ifdef NUKED_SC55_MULTI
	std::atomic<Dev> dev{Dev::Sc88Pro}; // written by a model switch (audio thread), read by the editor
#endif

	// One emulated SC-55 per instance; combined polyphony = N x 24/28.
	struct QueuedMidi {
		uint32_t frame;      // render-frame offset in the current block
		uint32_t offset;     // into midi_bytes
		uint32_t size;
		uint8_t port = 0;    // MIDI input (SC-88 Pro: 0 = IN A, 1 = IN B; SC-8850: 0..3 = A..D)
	};
	struct Instance {
		std::unique_ptr<Emulator> emu;
		std::vector<float> buf_l, buf_r; // rendered, not yet mixed
		size_t read_pos = 0;
		std::vector<QueuedMidi> queue;   // events for the current block
		float dc_l = 0.0f, dc_r = 0.0f;  // idle output offset to cancel
		float sil_lo_l = 0, sil_hi_l = 0, sil_lo_r = 0, sil_hi_r = 0; // span of the current silent run
#ifdef NUKED_SC55_ENGINE_88PRO
		emu88_context ctx = nullptr;     // SC-88 Pro / SC-8850 / SC-88 unit (88emu)
		std::shared_ptr<std::atomic<bool>> booted = std::make_shared<std::atomic<bool>>(false);
		int applied_map   = -1;          // tone map set on this unit's panel
		// pending panel-button sequence (non-blocking, advanced while rendering)
		int seq_len = 0, seq_pos = 0;
		uint32_t seq_mask[4] = {};
		uint32_t led_acc = 0;        // SC-8820: lamps ORed over a window (the firmware multiplexes them)
		uint32_t led_acc_frames = 0;
		uint32_t leds_shown = 0;     // last complete window
		uint32_t led_win = 0;
		uint32_t seq_frames[4] = {};
		uint32_t seq_left = 0;
		int seq_map = -1;
#endif
		// SC-55: MIDI bytes that did not fit into the emulated receive buffer (8 KiB ring, overwritten
		// without a check when full), handed on while the firmware takes bytes in (issue #63)
		std::vector<uint8_t> uart_wait;
		size_t uart_wait_pos = 0;
		bool awake = true;               // dynamic instance management
		uint64_t sleep_seq = 0;          // state-log position the instance is synced to
		std::vector<uint16_t> keys_at_sleep; // keys held when it fell asleep (lch * 128 + note)
		// background sync in progress (heap-allocated: keeps Instance movable)
		// (number of queued or running jobs; the SC-55 engines have at most one)
		uint64_t sched_seq = 0;          // 88emu: log position after the jobs already handed to the warmer
		std::shared_ptr<std::atomic<int>> warming =
		        std::make_shared<std::atomic<int>>(0);
		uint64_t silent_frames = 0;      // consecutive silent output
		float last_peak = 0.0f;          // diag: last block peak (after DC)
		double last_wake_ms = 0.0;       // diag: duration of last Wake()
		int last_wake_bytes = 0;         // diag: replayed MIDI bytes
	};
	std::vector<Instance> instances;
	bool emu_ok = false;
	std::unique_ptr<Emulator> power_on; // the units' state right after loading the ROMs (boot starts from it)
	void KeepPowerOnState(const EMU_Options& opts);

	PolyRouter router;
	WorkerPool pool;
	std::vector<uint8_t> midi_bytes; // storage for queued MIDI/SysEx

	StateLog state_log;
	std::vector<int> awake_list;
	bool dynamic_instances = true;
	int min_active = 1;
	uint32_t sleep_after_frames = 0;
	int wakes = 0, sleeps = 0;

	void ManageInstances(int incoming_note_ons);

	// Background sync of sleeping instances ("warmer"): keeps them close to
	// the current part/effect state so that waking only has to replay a tiny
	// remainder in the audio thread (avoids a dropout on the first wake).
	struct WarmJob {
		int instance = -1;
		uint64_t target_seq = 0;
		std::vector<StateLog::Entry> entries;
	};
	std::thread warmer_thread;
	std::mutex warmer_mutex;
	std::condition_variable warmer_cv;
	std::deque<WarmJob> warmer_jobs; // (88emu: several may wait while a unit is still booting)
	bool warmer_quit = false;
	uint64_t warmer_next_frame = 0, render_frame_count = 0;
	void StartWarmer();
	void StopWarmer();
	void WarmerLoop();
	void ScheduleWarming();
	void ReplayInto(Instance& inst, const std::vector<StateLog::Entry>& entries);
#ifdef NUKED_SC55_ENGINE_88PRO
	bool E88BootUnit(int i);
	void JoinBootThreads();
	std::vector<std::thread> boot_threads; // background boot of units 1..N-1
	void E88RenderFrames(Instance& inst, size_t frames);
	void E88StartMapSequence(Instance& inst, int map);
	void E88ApplyMapSync(Instance& inst, int map);
	void E88Drain(Instance& inst, size_t bytes, double extra_seconds);
#endif
	void UiTrackShort(const uint8_t* d, int port = 0);
	void UiResetParts();
	void HandleUiCommands();
#ifdef NUKED_SC55_ENGINE_88PRO
	static double ResetSettleSeconds(const StateLog::Entry& e);
#endif
	// Host MIDI held back after a reset sent from the SETUP menu, so that the firmware has
	// finished the reset before the next notes / controllers arrive (render frames)
	struct HeldEvent {
		uint64_t frame;
		clap_event_midi_t midi;
		clap_event_midi_sysex_t sysex;
		std::vector<uint8_t> bytes;
	};
	std::vector<HeldEvent> held_events;
	uint64_t hold_until = 0;
#ifdef NUKED_SC55_MULTI
	// Model switch off the audio thread: Process() starts switch_thread and answers with silence until it has finished
	// (the new model boots for up to several seconds); the MIDI of those blocks waits in switch_events.
	std::thread switch_thread;
	std::atomic<bool> switch_busy{false};
	std::vector<HeldEvent> switch_events; // audio thread only
	size_t switch_event_bytes = 0;
	std::vector<StateLog::Entry> switch_carry; // MIDI state of the old model, written by switch_thread
	static constexpr uint32_t kCarryFlag = 1u << 20; // private event flag: replayed state, handled like panel input
	uint64_t QueueCarriedState();
	void JoinSwitch();                    // waits for switch_thread (not from switch_thread itself)
	void StashSwitchEvents(const clap_process_t* process);
#endif
	// SETUP menu "MT-32": the SysEx messages that follow the GS Reset, sent one after the other
	struct ScriptStep {
		uint64_t frame;
		uint8_t port;
		std::vector<uint8_t> bytes;
	};
	std::vector<ScriptStep> script_steps;
	void SendMt32Mode();
	void ReleaseScriptSteps();
	std::vector<std::pair<const clap_event_header_t*, uint32_t>> block_events;
	uint32_t panel_button_bits = 0;  // emulated front-panel button held on unit 0
	int panel_button_blocks    = 0;  // blocks until it is released

	void Wake(int i);
	void Sleep(int i);

	int target_voices = 0;
	int partials_per_instance = 24;

	double render_sample_rate_hz = 0.0;
	double output_sample_rate_hz = 0.0;

	std::array<std::vector<float>, 2> render_buf = {};

	SpeexResamplerState* resampler = nullptr;
	bool do_resample               = false;
	double resample_ratio          = 0.0f;

	// Methods
	std::vector<std::filesystem::path> GetRomEnvDirs();
	std::vector<std::filesystem::path> GetRomBasePaths();

	void ProcessEvent(const clap_event_header_t* event, uint32_t render_frame);
	// SC-55: MIDI into a unit's receive buffer without overrunning it, and MCU steps that keep feeding it
	static void PostToUnit(Instance& inst, std::span<const uint8_t> data);
	static void FeedUart(Instance& inst);
	static void StepUnit(Instance& inst);
	static void DrainUnit(Instance& inst);
	static bool UnitDrained(const Instance& inst);
	void QueueMidi(PolyRouter::Mask mask, const uint8_t* data, size_t size,
	               uint32_t render_frame, uint8_t port = 0);
	void MeasureLoad();
	void RenderInstance(Instance& inst, uint32_t num_frames);

private:
	// Display SysEx (Roland model 45: text, 16 x 16 bitmaps, SC-8850 160 x 64 bitmaps) only changes the LCD,
	// which the panel shows from unit 0. It goes to unit 0 alone, is not logged for waking, and is
	// paced: the firmware takes display data in slowly (bitmaps are drawn on arrival), so a burst
	// (seeking in a song resends everything) would queue up for seconds and delay all MIDI behind
	// it. Waiting messages are coalesced per address (only the newest picture counts) and handed on
	// while unit 0 has less than kDispBacklog bytes waiting. Issue #42 (SC-8850), then all models.
	static constexpr size_t kDispBacklog = 512, kDispMax = 64, kDispBytes = 256;
	struct DispMsg { uint8_t port = 0; uint16_t size = 0; std::array<uint8_t, kDispBytes> bytes{}; };
	std::vector<DispMsg> disp_pending;       // oldest first, at most kDispMax
	bool disp_pace = true;                   // NUKED_SC55_NO_DISPPACE=1: old path (all units, unpaced)
	static bool IsDisplaySysEx(std::span<const uint8_t> msg);
	void DispQueue(std::span<const uint8_t> msg, uint8_t port);
	void DispFeed();
	bool DispReady() const;                // nothing waiting and unit 0 has room
public:
#ifdef NUKED_SC55_ENGINE_88PRO
	// SC-8820 (#126): 88emu feeds the firmware at a limited rate and does not report the bytes waiting for it. The
	// plug-in counts the bytes it sent to unit 0 and drains the count at kWireRate8820; display SysEx pass only while
	// the count is below the display limit, so they use what the notes leave of this rate. Measured with the Bad Apple
	// file: 6250 gave the steadiest notes (p99 delay 42 ms, 3125: 64 ms, 12500: 94 ms).
	static constexpr double kWireRate8820 = 6250.0;
	mutable double wire_bytes = 0;
	mutable uint64_t wire_frame = 0;
	void WireDecay() const;
#endif
	size_t MidiBacklog(int i) const;       // diagnostics: MIDI bytes unit i has not taken in yet
	size_t DispPending() const { return disp_pending.size(); }
public:
	// For the sample callback
	static void ReceiveSample(void* userdata, const AudioFrame<int32_t>& in);
	int NumInstances() const { return static_cast<int>(instances.size()); }
	int NumAwake() const
	{
		int n = 0;
		for (const auto& i : instances) n += i.awake;
		return n;
	}
	int ActivePartials(int instance) const;
	int SoundingPartials(int instance) const;

	// Diagnostics (tests only)
	struct InstanceDiag {
		bool awake; int load; uint64_t silent_frames; bool owns_notes;
		float last_peak; double last_wake_ms; int last_wake_bytes;
	};
	InstanceDiag Diag(int i) const;
#ifdef NUKED_SC55_ENGINE_88PRO
	int UnitToneMap(int i) const; // diagnostics: tone map per unit (panel LEDs)
#endif
	const PolyRouter& Router() const { return router; }

	// ---- UI / settings interface (all members thread-safe) ----------------
	struct UiPart {
		std::atomic<uint8_t> hit{0};   // max note level since last GUI read
		std::atomic<uint8_t> prog{0}, bank{0}, vol{100}, pan{64};
		std::atomic<uint8_t> rev{40}, cho{0}, expr{127};
		std::atomic<uint8_t> key_shift{0x40}; // GS 40 1x 16, 0x40 = 0 semitones
		std::atomic<bool> rhythm{false};
	};
	// Parts: SC-55 1..16; SC-88 Pro A01..A16 (MIDI IN A) and B01..B16 (IN B);
	// SC-8850 A01..D16 (IN A..D, the four USB cables). kMaxPorts: the most of any device of the build (array
	// sizes), NumPorts(): the MIDI INs of this device.
#if defined(NUKED_SC55_ENGINE_88PRO)
	static constexpr int kMaxPorts = 4;
	int NumPorts() const { return Is8850() ? 4 : (IsLa() || Is55E()) ? 1 : 2; }
	// The host-facing note ports: the multi plug-in keeps four for every model, and the
	// ports the current model lacks are dropped in ProcessEvent (issue #142)
#ifdef NUKED_SC55_MULTI
	static constexpr int NotePorts() { return 4; }
#else
	int NotePorts() const { return NumPorts(); }
#endif
#else
	static constexpr int kMaxPorts = 1;
	static constexpr int NumPorts() { return 1; }
	static constexpr int NotePorts() { return 1; }
#endif
	static constexpr int kMaxParts = kMaxPorts * 16;
	int NumParts() const { return NumPorts() * 16; }
private:
	std::array<std::vector<uint8_t>, kMaxPorts> ReleaseMissedKeys(int i);
public:
	std::array<UiPart, kMaxParts> ui_parts;
	std::atomic<int> ui_voices{0};      // sounding partials (all instances)
	std::atomic<int> ui_awake{1};       // awake emulator instances
	std::atomic<int> max_voices{256};   // user limit (setup menu)
	std::atomic<int> ui_command{0};     // 1 = all sound off, 2 = GS reset, 3/4 = PART </> button, 5 = ALL button (SC-88 Pro),
	                                    // 6 = GM reset, 7 = GM2 reset (SC-8850), 8/9 = System Mode 1/2 (SC-88, SC-88 Pro),
	                                    // 12 = XG reset (SC-8820: GS reset, then XG mode)
	// SETUP menu "System Mode" (SC-88, SC-88 Pro; last mode set from the menu): 0 = Mode 1, 1 = Mode 2
	std::atomic<int> system_mode{0}; // default Mode 1 (factory setting)
	bool HasGm2() const;
	bool HasXgReset() const; // SETUP > Send Reset > XG: SC-8820 (translated, XG mode) and SC-88 Pro (the firmware's own XG fallback)
	bool HasXg() const; // XG mode (SC-8820): XG Bank Select / Program Change / SysEx are translated, issue #95
	XgTranslate::Translator xg; // audio thread only
	void EmitXg(const XgTranslate::Msg& m, uint8_t port, uint32_t render_frame);
	bool HasSystemMode() const;
	// SC-88 Pro: XG System On initialises the module (the firmware's XG fallback mode); state log and router follow
#ifdef NUKED_SC55_ENGINE_88PRO
	bool XgOnResets() const { return Is88Pro(); }
#else
	bool XgOnResets() const { return false; }
#endif
	// Plugin settings as text (CLAP state, VST2 chunk)
#ifdef NUKED_SC55_MULTI
	static constexpr size_t kStateSize = 1024; // "NSC55P2 model=..." plus one line per model
#else
	static constexpr size_t kStateSize = 128;
#endif
	int StateString(char* buf, size_t size) const;
	bool ParseState(const char* buf);
	int ModelStateString(char* buf, size_t size) const; // settings of the running model ("NSC55P1 ...")
	bool ModelParseState(const char* buf);
	std::atomic<uint64_t> ui_awake_mask{1}; // awake units (bit i = unit i)
	std::atomic<bool> lcd_ready{false};   // units exist and may be read by the GUI
	// Held by Activate() while units are (re)created; the GUI's readers only try it and skip a
	// frame when busy (the VST2 bridge may re-activate from the audio thread, issue #63)
	mutable std::mutex units_mx;

	// Character-LCD memory of one unit (HD44780 DDRAM/CGRAM), for the panel. GUI thread.
	struct LcdSnapshot {
		uint8_t dd[80];
		uint8_t cg[64];
		bool on;
	};
	bool GetLcd(int unit, LcdSnapshot& out);

	int MaxSelectableVoices() const { return NumInstances() * partials_per_instance; }
	int PartialsPerInstance() const { return partials_per_instance; }
	void SetMaxVoices(int v);
	// Called by the GUI after a user change: tells the host that the plugin
	// state changed (CLAP state.mark_dirty, or the VST2 bridge's callback).
	void NotifyStateChanged();
	std::function<void()> state_changed_callback;
	const char* ModelName() const;
#ifdef NUKED_SC55_ENGINE_88PRO
	bool IsMk2() const { return Is55E() && e55_mk2; }
	bool e55_mk2 = false; // 88emu SC-55: the ROM set is the SC-55mkII's (Init)
	bool E55SetRoms();    // hands the ROM set to 88emu, sets e55_mk2
#else
	bool IsMk2() const { return model == Model::Sc55mk2_v1_01; }
#endif

	void* editor = nullptr; // opaque GUI object (Windows; Linux with NUKED_SC55_X11_EDITOR)

	// Tone map of the SC-88 Pro (front-panel SC-55 MAP / SC-88 MAP), stored in
	// the plugin state: 0 = SC-55, 1 = SC-88, 2 = SC-88 Pro (default = factory setting).
	float boot_dc_l = 0.0f, boot_dc_r = 0.0f; // idle offset measured on unit 0 after boot
	bool clone_units = true; // start units as copies of unit 0 (NUKED_SC55_NO_CLONE=1: boot each)
#ifdef NUKED_SC55_ENGINE_88PRO
	// Tone maps. SC-88 Pro: 0 = SC-55, 1 = SC-88, 2 = SC-88 Pro (front-panel SC-55 MAP / SC-88 MAP); SC-88: 0 SC-55,
	// 1 SC-88 (SETUP menu, all parts, issue #59); SC-8850 / SC-8820: 0 SC-55, 1 SC-88, 2 SC-88 Pro, 3 its own map;
	// MT-32 / CM-32L and SC-55: none. Each device boots with its own map (DefaultToneMap()). MapRounds(): presses
	// per map change (SC-8820: one press per round).
	int MaxToneMap() const { return (Is8850() || Is8820()) ? 3 : (IsLa() || Is55E()) ? 0 : Is88() ? 1 : 2; }
	int DefaultToneMap() const { return MaxToneMap(); }
	int MapRounds() const { return Is8820() ? 8 : (IsLa() || Is55E()) ? 1 : 2; }
	std::atomic<int> tone_map{2};
	int last_tone_map = 2;
	// Panel switches held in the GUI (bit = 88emu button of the device; MT-32: EMU88_MT32_BUTTON_*; SC-55: the
	// Nuked MCU button = 88emu SC-55 button), as given to the units, and the VALUE encoder (SC-8850) / SELECT
	// knob (MT-32) detents not yet passed on
	std::atomic<uint32_t> ui_panel_buttons{0};
	std::atomic<int> ui_encoder{0};
	// Lamps: SC-88 Pro unit 0's ALL view; SC-8850, SC-88: all switches; SC-8820: ORed over a short window;
	// MT-32: all units ORed (bit 0 = MIDI MESSAGE); SC-55: bit 0 = ALL, bit 1 = MUTE
	uint32_t PanelLeds() const;
	// --- SC-8820 ---
	static constexpr uint32_t kBtn8820InstMap = 1u, kBtn8820Preview = 2u;   // emu88_set_panel_buttons
	static constexpr uint32_t kLed8820MapShown = 0x100u;                     // emu88_get_panel_leds
	// bits 0-3 PART A level (4 blocks), 4-7 PART B level or map (55/88/88Pro/8820), 0x200 USB, 0x400 POWER
	// SC-8820: 0 SC-55, 1 SC-88, 2 SC-88 Pro, 3 SC-8820 (boots with the SC-8820 map)
	void E8820PanelInput();
	std::atomic<uint32_t> ui_leds8820{0}; // unit 0's lamps, ORed over ~40 ms (GUI, via PanelLeds)
	uint64_t gui_map_until = 0; // render frame up to which a map shown on unit 0 is the user's choice
	static int E8820ShownMap(uint32_t leds);
	// Interface style (SETUP menu, issue #67): 1 = SC-8820 (default; level display, part display and edit
	// buttons, issue #49, formerly "Pro"), 2 = SC-D70 (issue #86: the panel of the SC-D70, which has the
	// SC-8820's sound engine); stored in the state. 0 was the Basic panel, removed in issue #87: a state
	// with style=0 opens as SC-8820.
	std::atomic<int> ui_style{1};
	static constexpr int kNumStyles8820 = 3;
	// SC-D70 panel: MIDI lamp (host MIDI messages received), GS / GM lamps (last GM On / GM2 On / GM Off
	// or GS Reset / System Mode Set seen; the device starts in GS mode) and the output level meters
	// (peak after GAIN since the GUI last read it, left / right)
	std::atomic<uint32_t> ui_midi_in{0};
	std::atomic<int> ui_gm_mode{0};
	std::array<std::atomic<float>, 2> ui_peak{};
	void TrackGsGm(std::span<const uint8_t> m);
	// Pro: part parameters read from unit 0's work RAM (the firmware's own state, so also after
	// SysEx and resets) for the part display, and the GUI's edits sent as MIDI
	struct PartInfo8820 {
		uint8_t msb = 0, prog = 0, lsb = 0, vol = 100, pan = 64, rev = 40, cho = 0;
		bool rhythm = false, valid = false;
		char name[13] = {};   // tone name, or the drum set name on a rhythm part
	};
	PartInfo8820 PartInfo(int part);                     // GUI: copy of one part's parameters
	void UiSendShort(uint8_t s, uint8_t d1, uint8_t d2, int port); // GUI: MIDI to all units (in order)
	void E8820ReadParts();
	void E8820SendUiMidi();
private:
	std::array<PartInfo8820, 32> part_info8820{};
	std::mutex part_info_mx;                // audio thread publishes with try_lock (never waits)
	uint64_t parts_read_at = 0;             // render frame of the last read
	std::array<std::atomic<uint32_t>, 256> ui_midi{}; // GUI -> audio: port << 24 | d2 << 16 | d1 << 8 | s
	std::atomic<uint32_t> ui_midi_w{0}, ui_midi_r{0};
public:
	// --- SC-8850 ---
	// SC-8850: 0 SC-55, 1 SC-88, 2 SC-88 Pro, 3 SC-8850 (boots with the SC-8850 map)
	// The panel's INST MAP button sets the map of the part shown only (as on the device), while
	// tone_map is the setting for all parts. True while some part's map differs from what the
	// plug-in last set for all parts: the SETUP menu then marks no map (Issue #133).
	std::atomic<bool> ui_map_mixed{false};
	// Map the SETUP menu marks: tone_map while all parts follow it, else the map of the part shown on the panel
	std::atomic<int> ui_map_shown{3};
	std::atomic<bool> map_reapply{false}; // menu pick while mixed: send the map to all parts again
	// --- MT-32 / CM-32L ---
	// MT-32 / CM-32L: no tone maps
	// SETUP menu "Device" (stored in the state): the units are booted again as the new device
	static constexpr int kLaDevices = 4; // 0 = MT-32 (old), 1 = MT-32 (new), 2 = CM-32L, 3 = CM-64 (issue #150)
	static constexpr int kLaCm64 = 3;
	std::atomic<int> la_device{kLaCm64}; // default CM-64 (or the first device whose ROMs are there)
	std::atomic<int> la_pending_voices{-1}; // voice limit of a loaded state, applied when its device has booted
	// Voices per unit: 32 LA partials (MT-32, CM-32L); the CM-64 unit holds a CM-32L and a CM-32P (32 + 32)
	static constexpr int LaPartialsFor(const int d) { return d == kLaCm64 ? 64 : 32; }
	bool LaAvailable(int d) const;       // ROM set of device d present
	const char* LaVersion(int d) const;  // firmware version of its ROM set ("1.07"), "" if none
	int LaActive() const { return la_active.load(); } // device the units run as (-1 while none)
	// Text on unit 0's 20-character display (GUI thread; false while the units are rebooted)
	bool GetLaText(char* buf, size_t size);
	// Dots of unit 0's display as the LCD controller shows them, ROM and firmware-defined characters alike
	// (120 x 9: 20 cells of 6 x 9, 5 x 8 used; GUI thread; false while the units are rebooted)
	bool GetLaDots(uint8_t* dots, size_t size, unsigned screen = 0); // CM-64: screen 0 = ROM version display, 1 = part marks / volume
	// Emulated seconds each unit runs at boot (88emu default: 10 s). All three LA devices are past their
	// intro and take MIDI after 2 s (CM-32L not yet after 1 s); 3 s keeps a margin and boots 3x faster.
	static constexpr float kLaBootSeconds = 3.0f;
	static constexpr int kLaKnobStep = 4; // knob travel per detent (of 1023): 256 detents for the whole travel
private:
	std::atomic<int> la_active{-1};
	bool la_have[kLaDevices]        = {};  // ROM set found (Init)
	char la_version[kLaDevices][16] = {};  // its firmware version
	static constexpr emu88_device_id kLaDeviceIds[kLaDevices] = {EMU88_DEVICE_MT32_OLD, EMU88_DEVICE_MT32_NEW,
	                                                               EMU88_DEVICE_CM32L, EMU88_DEVICE_CM64};
	void LaPanelInput();
	void LaSwitchDevice();
public:
#else
	int MaxToneMap() const { return 2; }
	std::atomic<int> tone_map{2};
	int last_tone_map = 2;
#endif
#ifdef NUKED_SC55_ENGINE_88PRO
	// SC-88 Pro front panel (GUI thread writes, audio thread reads)
	std::atomic<float> gain_db{0.0f};      // GAIN knob in dB, kGainMinDb..kGainMaxDb; 0 = default
	std::atomic<int> preview_note{60};     // system parameter "Prevw Note" 0..127 (C-1..G9), C4 = 60
	std::atomic<uint64_t> mute_mask{0};    // MUTE per part (bit = part = port * 16 + MIDI channel), not stored
	std::atomic<int> ui_preview{0};        // 1 = PREVIEW pressed, 2 = released
	std::atomic<int> ui_preview_part{0};   // 0..31 = A01..B16
	static constexpr float kGainMinDb   = -12.0f, kGainMaxDb = 12.0f;
	// 88emu's output (DAC full scale = 1.0) sits about 5 dB under the SC-55 plugins (RMS and
	// peaks of the same songs); at GAIN 0 dB the SC-88 Pro is raised to their level. The SC-8850
	// sits another ~2.3 dB lower (RMS of e1m1/animus/grabbag vs. SC-88 Pro and SC-55); the SC-88
	// matches the SC-88 Pro with the same 5 dB (-20.8/-17.0/-18.6 dBFS vs. -20.8/-17.0/-18.5).
	float LevelMatchDb() const
	{
		return Is8850() ? 7.5f : IsLa() ? NUKED_SC55_LA_LEVEL_DB : Is55E() ? NUKED_SC55_55E_LEVEL_DB : 5.0f;
	}
	float GainFactor(float gain_db) const;           // output factor incl. LevelMatchDb()
	float GainFromLegacyVolume(int vol) const;       // old state "vol=0..1000" -> GAIN dB, same loudness
private:
	float applied_gain     = -1.0f; // < 0: not applied yet
	int preview_ch         = -1, preview_key = -1, preview_port = 0;
	uint64_t applied_mutes = 0;
	bool injecting         = false;
	// MIDI input selected by "F5 nn" port-select messages (nn = 1: IN A, 2: IN B, SC-8850
	// also 3: IN C, 4: IN D); applies to events of the first CLAP note port and to VST2
	uint8_t selected_port  = 0;
	static constexpr uint8_t kNoPort = 0xff; // multi plug-in: F5 chose an input the model does not have
	void InjectShort(uint8_t s, uint8_t d1, uint8_t d2, uint16_t port = 0);
public:
#endif
#ifdef NUKED_SC55_ENGINE_88PRO
	// Front panel of the SC-8850 / SC-88 / SC-88 Pro / SC-8820: the GUI drives unit 0's own panel (firmware
	// menus, LCD, LEDs). Edits made there are passed on to the other units and the state log.
	// SC-88 Pro: tone map keys, MUTE and PREVIEW stay plugin functions (all units, state).
private:
	uint32_t applied_buttons = 0; // switches given to unit 0 (MT-32: to all units)
	void E88PanelInput();
	void E88Forward(uint8_t port, const uint8_t* msg, size_t size);
	void E88PanelMutes(); // SC-8850, SC-88
public:
#endif

	// SC-55 / SC-55mk2 front panel (Issue #10): the GUI drives unit 0's own panel (firmware
	// LCD, ALL / MUTE lamps). Edits made there are read back from unit 0's parameter memory
	// and passed on to the other units and the state log.
	std::atomic<uint32_t> ui_panel_leds{0};    // unit 0's lamps: bit 0 = ALL, bit 1 = MUTE
#ifndef NUKED_SC55_ENGINE_88PRO
	std::atomic<uint32_t> ui_panel_buttons{0}; // switches held in the GUI (bit = Nuked MCU button)
	uint32_t PanelLeds() const { return ui_panel_leds.load(std::memory_order_relaxed); }
	std::atomic<float> gain_db{0.0f};          // GAIN knob in dB, kGainMinDb..kGainMaxDb; 0 = default
	static constexpr float kGainMinDb = -12.0f, kGainMaxDb = 12.0f;
	static constexpr float kLevelMatchDb = 0.0f; // 0 dB = the level the SC-55 plugins always had
	static float GainFactor(float gain_db);
#endif
private:
#ifndef NUKED_SC55_ENGINE_88PRO
	float applied_gain = -1.0f;    // < 0: not applied yet
#else
	// 88emu SC-55: unit 0's parameter memory (SRAM 0..6FF and the Rx switch bytes) read each block
	std::array<uint8_t, 0x6000> sram55{};
#endif
	const uint8_t* E55Sram(int unit);                 // unit 0's parameter memory (read only)
	uint8_t E55Peek(int unit, uint16_t addr) const;    // one byte of a unit's SRAM
	void E55Poke(int unit, uint16_t addr, uint8_t v);
	static bool E55HasUnit(const Instance& inst);
#ifndef NUKED_SC55_ENGINE_88PRO
	uint32_t applied_buttons = 0;
#endif
	uint64_t panel_active_until = 0; // render frame until which unit 0's edits are passed on
	std::array<uint8_t, 0x700> panel_seen{}; // unit 0's parameter memory (SRAM 0..6FF) as last seen
	bool panel_seen_valid = false;
	uint16_t applied_mute55 = 0xffff; // part MUTE flags applied to the other units (bit = GS block)
	std::array<uint8_t, 8> rx_seen55{}; // unit 0's system Rx switches as last seen
	bool all_mute55 = false;          // ALL + MUTE: whole module silent
	void E55PanelInput();
	void E55PanelPump();
	std::span<const uint16_t> E55RxSwitches() const;
	void E55ApplyRxSwitches(Instance& inst);
	void E55ApplyMutes(Instance& inst, uint16_t rx);
public:
#ifdef NUKED_SC55_ENGINE_88PRO
private:
	// SC-88 / SC-88 Pro: the firmware logs every panel edit as a GS parameter change (a ring in
	// its work RAM); the plugin reads the new entries after each block and passes them on as DT1.
	int edit_cursor  = -1;   // next unread byte of the log (-1: start at the current end)
	uint32_t gui_buttons = 0; // switches held in the GUI as last seen (ALL-mode handling)
	bool all_eq_on   = true; // SC-88: ALL + EQ, EQ switch of all parts (applied as GS parameters)
	void E88EditPump();
	void E88SendAll(uint8_t port, const uint8_t* msg, size_t size);
	// Panel functions of unit 0 without a GS parameter (SELECT + ..., confirmed with ALL):
	// Initialize GM / CM-64 and Set Mode 1 / 2 are repeated on the other units and logged.
	void E88PanelConfirm(uint32_t buttons);
	void E88PanelTune();
	void E88StartCm64(Instance& inst);
	void E88Cm64Sync(Instance& inst);
	uint32_t confirm_prev = 0;     // GUI switches at the last check
	uint64_t panel_used_until = 0; // render frame until which unit 0's master tune is passed on
	uint8_t tune_seen[2] = {0x04, 0x00};
public:
	// SC-8850: edits are read back from unit 0 with GS data requests; MUTE and SOLO are taken
	// from unit 0 and applied to all units.
	bool GetLcdDots(uint8_t* dots, size_t size, bool& on); // unit 0, 160 x 64, one byte per dot
	static constexpr int kLcdW = 160, kLcdH = 64;
private:
	// GS dot display (45 10 01 00..10 05 7F, pages 1..10; page select 45 10 20 00): the SC-8850
	// firmware shows the text messages but ignores the 16 x 16 bitmaps, so the plugin keeps the
	// pages itself and lays the shown one over the level meters of the play screen.
	static constexpr double kDotShowSeconds = 3.2;
	std::array<std::array<uint16_t, 16>, 10> dot_pages{}; // per page 16 rows, bit 15 = left
	int dot_page        = 0;                 // page shown (0..9)
	uint64_t dot_until  = 0;                 // render frame at which the bitmap disappears
	std::array<std::atomic<uint16_t>, 16> ui_dots{}; // bitmap for the GUI
	std::atomic<bool> ui_dots_on{false};
	void DotSysEx(std::span<const uint8_t> msg);
	void DotShow(bool on);
	struct SyncReq {
		uint8_t port, a0, a1, a2, size;
		uint8_t tries = 0;
		uint64_t sent_frame = 0;
		bool map_probe = false; // tone map baseline read: answer is only recorded (Issue #133)
	};
	std::array<int16_t, kMaxParts> map_ref{}, map_cur{}; // tone map bytes per part (baseline / now), -1 = unknown
	bool map_probe_pending = false;                      // baseline read queued once the firmware has applied the menu map
	uint64_t map_probe_at  = 0;
	void E88MapTrack(int part, int value, bool baseline);
	void E88MapShown();
	std::vector<SyncReq> sync_queue;       // requests still to send (the last one next)
	std::vector<SyncReq> sync_outstanding; // sent, answer pending
	std::vector<int16_t> sync_base;        // last known value per (port, address); -1 = unknown
	std::vector<uint8_t> sync_in;          // unit 0 MIDI output not yet parsed
	std::array<uint64_t, kMaxParts + 1> host_change{}; // render frame of the host's last state change (part / [kMaxParts] = SysEx)
	bool sync_dirty = false;               // panel input that may have edited parameters since the last pass started
	uint64_t sync_parts = 0;               // parts shown on the panel during that input (bit = A01..D16)
	bool sync_drums = false;               // ... with the DRUM menu open
	bool sync_full  = false;               // ... ENTER pressed (utilities may change any part)
	uint64_t panel_frame = 0;              // render frame of the last panel input
	void E88SyncStart(bool boot);
	void E88SyncPump(Instance& inst, bool forward, uint64_t now);
	void E88SyncAnswer(const SyncReq& req, const uint8_t* data, int n, bool forward);
	void E88SyncBoot(Instance& inst);
public:
#endif
	// Tone map keys of the plug-in (SC-88 Pro). SC-8850, SC-88: INST MAP on the panel, per part (synchronised like
	// other panel edits); MT-32, SC-55: none. SC-8820: INST MAP presses of the plug-in (E88StartMapSequence).
	bool HasToneMap() const
	{
#if defined(NUKED_SC55_ENGINE_88PRO)
		return Is88Pro() || Is8820();
#else
		return false;
#endif
	}

private:

	void RenderAudio(const uint32_t num_frames);

	void ResampleAndPublishFrames(const uint32_t num_out_frames,
	                              float* out_left, float* out_right);
};
