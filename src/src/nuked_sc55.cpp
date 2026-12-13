#include <chrono>
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include <string_view>
#include <fstream>
#include <cctype>
#if defined(__GLIBC__)
#include <malloc.h>
#endif

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#endif

#include "nuked-sc55/common/rom_loader.h"
#include "nuked_sc55.h"
#if defined(_WIN32) || defined(NUKED_SC55_X11_EDITOR) || defined(NUKED_SC55_COCOA_EDITOR)
#include "gui/editor.h"
#endif
#ifdef NUKED_SC55_EMBED_ROMS
#include "embedded_roms.h"
#endif

#ifndef NUKED_SC55_POLY_TARGET_VOICES
#define NUKED_SC55_POLY_TARGET_VOICES 128
#endif

static std::string get_env_var(const char* var_name);

#ifdef NUKED_SC55_ENGINE_88PRO
// SC-8850: tone map for all parts from the SETUP menu (Bank Select LSB); SC-88: the same (ALL + INST MAP, Issue #59)
constexpr uint32_t kRam8850CurPart = 0x01060349; // SC-8850: part shown on the panel, 0..63 = A01..D16
#endif

// #define DEBUG

//----------------------------------------------------------------------------
// Simple debug logging
#ifdef DEBUG

#include <cstdarg>

static FILE* logfile = nullptr;

static void log_init()
{
	if (logfile) {
		return;
	}

#ifdef _WIN32
	if (fopen_s(&logfile, "D:\\nuked-sc55-clap.log", "wb") != 0) {
		logfile = nullptr;
	}
#else
	logfile = fopen("/Users/jnovak/nuked-sc55-clap.log", "wb");
#endif
}

static void _log(const char* fmt, ...)
{
	if (!logfile) {
		return;
	}

	va_list args;
	va_start(args, fmt);

	vfprintf(logfile, fmt, args);
	fprintf(logfile, "\n");
	fflush(logfile);

	va_end(args);
}

static void log_shutdown()
{
	if (logfile) {
		fclose(logfile);
		logfile = nullptr;
	}
}

#define log(...) _log(__VA_ARGS__)
#else

static void log_init() {}
static void log_shutdown() {}

#define log(...)
#endif

//----------------------------------------------------------------------------

// Get the environment variable value from the provided name,
// if the variable exists. Returns an empty string if the
// variable does not exist, or is empty
static std::string get_env_var(const char* var_name)
{
	std::string env_var = {};
#ifdef _WIN32
	auto size = GetEnvironmentVariableA(var_name, nullptr, 0);
	if (size > 0) {
		// Note, 'size' includes the null terminator
		env_var.resize(size - 1);
		GetEnvironmentVariableA(var_name, env_var.data(), size);
	}
#else
	const char* env_var_c_str = getenv(var_name);
	if (env_var_c_str) {
		env_var = env_var_c_str;
	}
#endif
	return env_var;
}

#ifdef _WIN32
constexpr auto PathSeparator = std::string_view(";");
#else
constexpr auto PathSeparator = std::string_view(":");
#endif

extern std::string plugin_path;
extern std::mutex plugin_path_mutex;

NukedSc55::NukedSc55(const clap_plugin_t _plugin_class,
                     const clap_host_t* _host, const Model _model)
{
	log_init();

	{
		std::lock_guard lock(plugin_path_mutex);
		path = plugin_path;
	}
	log("Plugin path: %s", path.string().c_str());

	plugin_class = _plugin_class;

	plugin_class.plugin_data = this;

	host  = _host;
	model = _model;
#ifdef NUKED_SC55_MULTI
	dev = DevOfModel(model);
#endif
#ifdef NUKED_SC55_ENGINE_88PRO
	tone_map      = DefaultToneMap(); // each device boots with its own map
	last_tone_map = DefaultToneMap();
#endif
}

#ifdef NUKED_SC55_ENGINE_88PRO
NukedSc55::Dev NukedSc55::DevOfModel(const Model m)
{
	switch (m) {
	case Model::Sc8850: return Dev::Sc8850;
	case Model::Sc88: return Dev::Sc88;
	case Model::Sc8820: return Dev::Sc8820;
	case Model::Mt32: return Dev::La;
	case Model::Sc55E: return Dev::Sc55E;
	default: return Dev::Sc88Pro;
	}
}
#endif

const clap_plugin_t* NukedSc55::GetPluginClass()
{
	return &plugin_class;
}

// Get a list of potential ROM directories from an environment variable
// if it is set to a non-empty value. The paths must be absolute directory
// paths. Entries must be separated by the OS PATH separator
std::vector<std::filesystem::path> NukedSc55::GetRomEnvDirs()
{
	constexpr char env_rom_dir_name[]        = "SOUNDCANVAS_ROM_PATH";
	std::vector<std::filesystem::path> paths = {};
	const auto env_dir_list = get_env_var(env_rom_dir_name);
	if (env_dir_list.empty()) {
		return paths;
	}
	// NOTE: this used to use std::views::split(env_dir_list,
	// PathSeparator), but that relies on GCC's ranges implementation of
	// split_view, which differs meaningfully between GCC 11 and GCC 13: on
	// GCC 11 the inner range's begin()/end() are different types (iterator
	// vs. default_sentinel_t), which std::string's iterator-pair
	// constructor can't deduce against, while GCC 13 supports it. To avoid
	// depending on that version-sensitive behaviour at all, this now does
	// plain find()/substr() tokenizing instead.
	constexpr char separator = PathSeparator[0];

	size_t pos = 0;
	while (pos <= env_dir_list.size()) {
		const size_t next = env_dir_list.find(separator, pos);
		const size_t len = (next == std::string::npos) ? std::string::npos
		                                               : next - pos;
		const std::string token = env_dir_list.substr(pos, len);

		if (!token.empty()) {
			auto dir = std::filesystem::path(token);
			if (dir.is_relative()) {
				log("Error: path is relative: %s",
				    dir.string().c_str());
			} else {
				std::error_code ec;
				if (std::filesystem::is_directory(dir, ec)) {
					paths.push_back(dir);
				} else if (ec) {
					log("Error getting directory status: %s",
					    ec.message().c_str());
				}
			}
		}

		if (next == std::string::npos) {
			break;
		}
		pos = next + 1;
	}

	return paths;
}

std::vector<std::filesystem::path> NukedSc55::GetRomBasePaths()
{
	auto paths = GetRomEnvDirs();

	const char* default_rom_dir = "ROMs";

	// Try the Resources folder inside the application bundle first on macOS
#ifdef __APPLE__
	paths.push_back(path / "Resources" / default_rom_dir);
#endif

	const char* resources_dir = "Nuked-SC55-Resources";
	paths.push_back(path.parent_path() / resources_dir / default_rom_dir);

	return paths;
}

bool NukedSc55::Init(const clap_plugin* _plugin_instance)
{
	log("Init");

	plugin_instance = _plugin_instance;
#ifdef NUKED_SC55_MULTI
	// Multi plug-in: which models have ROMs; start with the highest one (a state or the INI may choose another)
	ScanEntries();
	ReadIni();
	int start = -1;
	if (ini_model >= 0 && entry_have[ini_model]) start = ini_model;
	else if (ini_model >= 0) log("INI: model %s has no ROMs, using the highest model", EntryKey(ini_model));
	for (int e = kNumEntries - 1; e >= 0 && start < 0; --e)
		if (entry_have[e]) start = e;
	if (start < 0) {
		log("Multi: no ROM set found");
		return false;
	}
	SetEntry(start);
	entry_request = start;
	if (!InitModel()) return false;
	ApplyIni(start);
	return true;
#else
	if (!InitModel()) return false;
	// The INI next to the plug-in (issue #155): start values; a state the host loads afterwards replaces them
	ReadIni();
	int section = 0;
#if defined(NUKED_SC55_DEVICE_LA)
	// MT-32 plug-in: "device=" chooses the start device; its section applies (Activate() starts the same device:
	// the chosen one, else the first of CM-64, CM-32L, MT-32 (new), MT-32 (old) whose ROM set is there)
	if (ini_model >= 0 && la_have[ini_model]) la_device = ini_model;
	else if (ini_model >= 0) log("INI: device %d has no ROMs, using the default", ini_model);
	section = la_device.load();
	for (const int d : {section, 3, 2, 1, 0})
		if (la_have[d]) { section = d; break; }
#endif
	ApplyIni(section);
	return true;
#endif
}

bool NukedSc55::InitModel()
{
	// Polyphony target: compile-time default, overridable at runtime via
	// the NUKED_SC55_POLY_VOICES environment variable (24..1536).
	target_voices = NUKED_SC55_POLY_TARGET_VOICES;
#ifdef NUKED_SC55_MULTI
	if (IsLa()) target_voices = 64; // as the MT-32 plug-in (its units all run, see below)
#endif
	if (const auto env = get_env_var("NUKED_SC55_POLY_VOICES"); !env.empty()) {
		target_voices = std::atoi(env.c_str());
	}
#if defined(NUKED_SC55_ENGINE_88PRO)
	if (Is8850()) {
		partials_per_instance = 128; // SC-8850: 128 voices per unit (two XP tone generators)
	} else if (IsLa()) {
		partials_per_instance = kMulti ? LaPartialsFor(la_device.load()) : 32; // MT-32 / CM-32L: 32 partials per unit, CM-64: 64
		if (kMulti) target_voices = 2 * partials_per_instance; // two units (the standalone plug-in switches in Activate())
	} else if (Is55E()) {
		if (!E55SetRoms()) return false; // also tells v1.21 from the mkII
		partials_per_instance = e55_mk2 ? 28 : 24;
	} else {
		partials_per_instance = 64; // SC-88 Pro, SC-88, SC-8820: 64 voices per unit
	}
#else
	partials_per_instance = (model == Model::Sc55mk2_v1_01) ? 28 : 24;
#endif
	target_voices = std::clamp(target_voices, partials_per_instance,
	                           partials_per_instance * PolyRouter::MaxInstances);
	const int num_instances = (target_voices + partials_per_instance - 1) /
	                          partials_per_instance;
	log("Poly: %d voices requested -> %d instances (%d partials)",
	    target_voices, num_instances, num_instances * partials_per_instance);

	// InitModel() runs again on every model switch: start from the defaults, so that what an earlier model set (MT-32 /
	// CM-32L switch the dynamic unit management off) does not stay in force for the next one.
	dynamic_instances = true;
	min_active        = 1;
	if (const auto env = get_env_var("NUKED_SC55_POLY_DYNAMIC"); env == "0") {
		dynamic_instances = false;
	}
#ifdef NUKED_SC55_ENGINE_88PRO
	// MT-32 / CM-32L: all units run from the start and get every message. A sleeping unit would
	// have to be woken by replaying the SysEx state at MIDI wire speed (issue #69: faster corrupts
	// the patch memory), which takes seconds; one unit costs little CPU.
	if (IsLa()) dynamic_instances = false;
#endif
	if (const auto env = get_env_var("NUKED_SC55_POLY_MIN_ACTIVE"); !env.empty()) {
		min_active = std::atoi(env.c_str());
	}
	min_active = std::clamp(min_active, 1, num_instances);

	instances.clear();
	instances.resize(num_instances);
	awake_list.reserve(num_instances);

#ifdef NUKED_SC55_ENGINE_88PRO
	// SC-88 Pro / SC-8850 through 88emu: units are created and booted in Activate().
	router.Init(num_instances);
	router.SetCapacity(partials_per_instance);
	{
#if defined(NUKED_SC55_EMBED_ROMS)
		if (IsLa()) {
			// Single-file build: one ROM set per LA device (location 0 = MT-32 old, 1 = MT-32 new,
			// 2 = CM-32L), each as written by p256_builder.la_blob(): "NKLA1" header, version text,
			// sizes, then control, wave and reverb. Devices without a set stay unavailable.
			const uint8_t* cm32p_blob = nullptr;
			size_t cm32p_size         = 0;
			for (int k = 0; k < g_embedded_rom_count; ++k) {
				const auto& r = g_embedded_roms[k];
				const size_t n = static_cast<size_t>(r.end - r.begin);
				if (r.location == kLaCm64 && n >= 40 && std::memcmp(r.begin, "NKP32\0\0\0", 8) == 0) {
					cm32p_blob = r.begin; // the CM-32P set, written by p256_builder.cm32p_blob()
					cm32p_size = n;
					continue;
				}
				if (r.location >= kLaCm64 || n < 40 || std::memcmp(r.begin, "NKLA1\0\0\0", 8) != 0) continue;
				uint32_t sz[3];
				std::memcpy(sz, r.begin + 24, sizeof(sz));
				if (40ull + sz[0] + sz[1] + sz[2] > n) continue;
				const uint8_t* ctl = r.begin + 40;
				if (emu88_set_la_rom_images(kLaDeviceIds[r.location], ctl, sz[0], ctl + sz[0], sz[1],
				                            ctl + sz[0] + sz[1], sz[2]) != EMU88_RC_OK) {
					log("88emu: embedded LA ROM set %d invalid", r.location);
					continue;
				}
				la_have[r.location] = true;
				std::memcpy(la_version[r.location], r.begin + 8, 15);
			}
			// CM-64 = CM-32L + CM-32P: header "NKP32", version text, sizes of program and three waves, then the images
			if (cm32p_blob && la_have[2]) {
				uint32_t sz[4];
				std::memcpy(sz, cm32p_blob + 24, sizeof(sz));
				const uint8_t* p = cm32p_blob + 40;
				if (40ull + sz[0] + sz[1] + sz[2] + sz[3] <= cm32p_size &&
				    emu88_set_cm32p_rom_images(p, sz[0], p + sz[0], sz[1], p + sz[0] + sz[1], sz[2],
				                               p + sz[0] + sz[1] + sz[2], sz[3]) == EMU88_RC_OK) {
					la_have[kLaCm64] = true;
					std::snprintf(la_version[kLaCm64], sizeof(la_version[kLaCm64]), "%s", la_version[2]);
				} else {
					log("88emu: embedded CM-32P ROM set invalid");
				}
			}
			if (!la_have[0] && !la_have[1] && !la_have[2]) {
				instances.clear();
				return false;
			}
		} else if (!Is55E()) { // (SC-55 on 88emu: the ROM set was handed over in E55SetRoms())
			// Single-file build: the normalized ROM set is linked into the binary
			// (locations 0..3 = control, wave A, wave B, wave C; SC-8850: internal, program,
			// data, wave; SC-88: control and the four wave chips as dumped); no file access.
			const uint8_t* rp[5] = {};
			size_t rn[5]         = {};
			EmbeddedImages(rp, rn);
			const emu88_return_code rc =
			        Is8850()   ? emu88_set_sc8850_rom_images(rp[0], rn[0], rp[1], rn[1], rp[2], rn[2], rp[3], rn[3])
			        : Is8820() ? emu88_set_sc8820_rom_images(rp[0], rn[0], rp[1], rn[1], rp[2], rn[2], rp[3], rn[3])
			        : Is88()   ? emu88_set_sc88_rom_images(rp[0], rn[0], rp[1], rn[1], rp[2], rn[2], rp[3], rn[3], rp[4], rn[4])
			                   : emu88_set_sc88pro_rom_images(rp[0], rn[0], rp[1], rn[1], rp[2], rn[2], rp[3], rn[3]);
			if (rc != EMU88_RC_OK) {
				log("88emu: embedded ROM set invalid");
				instances.clear();
				return false;
			}
		}
#else
#ifndef NUKED_SC55_MULTI // (multi plug-in: all ROM folders were added in ScanEntries())
		if (!Is55E()) { // (SC-55 on 88emu: the ROM paths were added in E55SetRoms())
			for (const auto& base : GetRomBasePaths()) {
				emu88_add_rom_path((base / "SC-88Pro").string().c_str());
				emu88_add_rom_path((base / "SC-8850").string().c_str());
				emu88_add_rom_path((base / "SC-88").string().c_str());
				emu88_add_rom_path((base / "SC-8820").string().c_str());
				emu88_add_rom_path((base / "MT-32").string().c_str());
				emu88_add_rom_path((base / "CM-32P").string().c_str()); // the CM-64 needs the CM-32L and CM-32P sets
				emu88_add_rom_path((base / "CM-64").string().c_str());
				emu88_add_rom_path(base.string().c_str());
			}
		}
#endif
		if (IsLa()) {
			for (int d = 0; d < kLaDevices; ++d) {
				la_have[d] = emu88_is_device_available(kLaDeviceIds[d]) != 0;
				std::snprintf(la_version[d], sizeof(la_version[d]), "%s", la_have[d] ? "?" : "");
			}
		}
#endif
	}
	emu_ok     = true;
	max_voices = MaxSelectableVoices();
	if (IsLa()) max_voices = partials_per_instance; // default 32 voices = one unit, like the device
	{
		const int hw = static_cast<int>(std::thread::hardware_concurrency());
		const int threads = std::clamp(std::min(num_instances, hw - 1) - 1, 0, num_instances - 1);
		pool.Start(threads);
	}
	return true;
#endif

	// The emulator only keeps its LCD memory (text, bitmap and level-meter
	// glyphs) up to date while a backend is attached; the panel renders that
	// memory itself, so attach one that draws nothing.
	struct PanelLcdBackend final : LCD_Backend {
		bool Start(const lcd_t&) override { return true; }
		void Stop() override {}
		void Render() override {}
	};
	static PanelLcdBackend panel_lcd_backend;
	clone_units = get_env_var("NUKED_SC55_NO_CLONE") != "1";
	const EMU_Options opts = {.lcd_backend    = &panel_lcd_backend,
	                          .nvram_filename = std::filesystem::path{}};
	for (auto& inst : instances) {
		inst.emu = std::make_unique<Emulator>();
		if (!inst.emu->Init(opts)) {
			log("emu->Init failed");
			instances.clear();
			return false;
		}
	}
	router.Init(num_instances);
	router.SetCapacity(partials_per_instance);

#ifdef NUKED_SC55_EMBED_ROMS
	// Single-file build: the ROM images are linked into the binary
	// (see embedded_roms.h); no external ROM directory is needed.
	{
		RomsetInfo info = {};
		for (int k = 0; k < g_embedded_rom_count; ++k) {
			const auto& r = g_embedded_roms[k];
			info.rom_data[r.location].assign(r.begin, r.end);
		}
		// Same post-processing as the file loader (unscrambles waveroms)
		if (!LoadRomset(info, nullptr)) {
			log("Embedded ROM post-processing failed");
			instances.clear();
			return false;
		}
		const auto embedded_romset = static_cast<Romset>(g_embedded_romset);
		for (auto& inst : instances) {
			// With cloned units only unit 0 needs the ROMs; the others receive
			// them together with its state in Activate().
			if (clone_units && &inst != &instances[0]) continue;
			RomLocationSet loaded = {};
			if (!inst.emu->LoadRoms(embedded_romset, info, &loaded)) {
				log("`emu->LoadRoms()` failed (embedded ROMs)");
				instances.clear();
				return false;
			}
		}
		log("Loaded embedded ROMs: %s", g_embedded_romset_name);
		// All units run the same ROM set: one shared copy of the wave ROMs.
		for (size_t k = 1; k < instances.size(); ++k) {
			instances[k].emu->ShareWaveRomsFrom(*instances[0].emu);
		}
		emu_ok = true;
		max_voices = MaxSelectableVoices();
		KeepPowerOnState(opts);

		const int hw = static_cast<int>(std::thread::hardware_concurrency());
		const int threads = std::clamp(std::min(num_instances, hw - 1) - 1,
		                               0, num_instances - 1);
		pool.Start(threads);
		return true;
	}
#endif

	auto rom_paths = GetRomBasePaths();
	for (const auto& base_path : rom_paths) {
		auto rom_path      = base_path;
		const char* romset = "";

		switch (model) {
		case Model::Sc55_v1_00:
			romset = "mk1-v1.00";
			rom_path /= "SC-55-v1.00";
			break;
		case Model::Sc55_v1_10:
			romset = "mk1-v1.10";
			rom_path /= "SC-55-v1.10";
			break;
		case Model::Sc55_v1_20:
			romset = "mk1-v1.20";
			rom_path /= "SC-55-v1.20";
			break;
		case Model::Sc55_v1_21:
			romset = "mk1-v1.21";
			rom_path /= "SC-55-v1.21";
			break;
		case Model::Sc55_v2_00:
			romset = "mk1-v2.00";
			rom_path /= "SC-55-v2.00";
			break;
		case Model::Sc55mk2_v1_01:
			romset = "mk2-v1.01";
			rom_path /= "SC-55mk2-v1.01";
			break;
		default: assert(false);
		}

		log("Trying ROM dir: %s", rom_path.string().c_str());

		// SC-55mk2: prefer a Capital-Tone-Fallback patched rom2 (from
		// shingo45endo/sc55mk2-ctf-patcher) if one is present; the plain
		// mk2 firmware stays silent on missing variation tones. A specific
		// romset can be forced with NUKED_SC55_MK2_ROMSET (e.g. "mk2-v1.01"
		// to disable CTF).
		std::vector<std::string> candidates;
		if (model == Model::Sc55mk2_v1_01) {
			if (const auto forced = get_env_var("NUKED_SC55_MK2_ROMSET");
			    !forced.empty()) {
				candidates.push_back(forced);
			} else {
				candidates = {"mk2-ctf-sc55-drum-sc55-v1.21",
				              "mk2-ctf-sc55-drum-sc55-v2.00",
				              "mk2-ctf-strict-sc55-drum-sc55-v1.21",
				              "mk2-ctf-strict-sc55-drum-sc55-v2.00",
				              "mk2-ctf-mk2-drum-sc55-v1.21",
				              "mk2-ctf-mk2-drum-sc55-v2.00",
				              romset};
			}
		} else {
			candidates.push_back(romset);
		}

		std::unique_ptr<common::LoadRomsetResult> result;
		for (const auto& candidate : candidates) {
			auto attempt = std::make_unique<common::LoadRomsetResult>();
			common::RomOverrides rom_overrides;
			const auto err = common::LoadRomset(rom_path,
			                                    candidate,
			                                    common::RomLoader::Hashing,
			                                    rom_overrides,
			                                    *attempt);
			if (err == common::LoadRomsetError{}) {
				log("Loaded romset: %s", candidate.c_str());
				result = std::move(attempt);
				break;
			}
		}
		if (!result) {
			log("`common::LoadRomset()` failed. Trying next directory");
			continue;
		}
		auto& load_result = *result;
		for (auto& inst : instances) {
			if (clone_units && &inst != &instances[0]) continue; // see above
			RomLocationSet loaded = {};
			if (!inst.emu->LoadRoms(load_result.romset,
			                        load_result.romset_info,
			                        &loaded)) {
				log("`emu->LoadRoms()` failed");
				instances.clear();
				return false;
			}
		}
		// All units run the same ROM set: one shared copy of the wave ROMs.
		for (size_t k = 1; k < instances.size(); ++k) {
			instances[k].emu->ShareWaveRomsFrom(*instances[0].emu);
		}
		emu_ok = true;
		max_voices = MaxSelectableVoices();
		KeepPowerOnState(opts);

		// Worker threads: one per instance at most, leave one core free.
		const int hw = static_cast<int>(std::thread::hardware_concurrency());
		const int threads = std::clamp(std::min(num_instances, hw - 1) - 1,
		                               0, num_instances - 1);
		pool.Start(threads);
		return true;
	}
	log("Init failed, tried all ROM directories");
	instances.clear();
	return false;
}

// The emulator's Reset() only resets the CPUs' registers: RAM, the cycle counters (the main CPU
// keeps counting, the sub-CPU starts again from 0), UART state and the PCM chip would stay from the
// previous run. A re-activated plugin then boots its units from that state, and the SC-55mk2
// firmware could crash shortly after. A copy of the state right after loading the ROMs lets every
// boot start like a unit that was just switched on.
void NukedSc55::KeepPowerOnState(const EMU_Options& opts)
{
	power_on = std::make_unique<Emulator>();
	if (!power_on->Init(opts)) {
		power_on.reset();
		return;
	}
	power_on->CopyStateFrom(*instances[0].emu);
}

// Gives freed heap memory back to the OS. Stopping the units frees the cores' work memory and ROM copies (tens to
// hundreds of MB for the 88emu models), but the C library keeps most of it in its arenas (glibc: one per boot thread),
// so after model switches in the multi plug-in the process stayed 100-200 MB above what the running model needs.
static thread_local bool tl_switch_worker = false; // true on the multi plug-in's model switch thread

static void TrimHeap()
{
#if defined(__GLIBC__)
	malloc_trim(0);
#elif defined(_WIN32)
	HeapCompact(GetProcessHeap(), 0);
#endif
}

void NukedSc55::StopUnits()
{
	std::lock_guard units_lock(units_mx);
	lcd_ready = false;
	StopWarmer();
#ifdef NUKED_SC55_ENGINE_88PRO
	JoinBootThreads();
#endif
	pool.Stop();
#ifdef NUKED_SC55_ENGINE_88PRO
	for (auto& inst : instances) {
		if (inst.ctx) {
			emu88_free_context(inst.ctx);
			inst.ctx = nullptr;
		}
	}
#endif
	TrimHeap();
}

void NukedSc55::Shutdown()
{
#if defined(_WIN32) || defined(NUKED_SC55_X11_EDITOR) || defined(NUKED_SC55_COCOA_EDITOR)
	if (editor) {
		editor::Destroy(editor);
		editor = nullptr;
	}
#endif
#ifdef NUKED_SC55_MULTI
	JoinSwitch();
#endif
	StopUnits();
	log("Shutdown");

	if (resampler) {
		speex_resampler_destroy(resampler);
		resampler = nullptr;
	}
	log_shutdown();
}

void NukedSc55::ReceiveSample(void* userdata, const AudioFrame<int32_t>& in)
{
	assert(userdata);
	auto inst = reinterpret_cast<Instance*>(userdata);

	AudioFrame<float> out = {};
	Normalize(in, out);

	inst->buf_l.push_back(out.left);
	inst->buf_r.push_back(out.right);
}

bool NukedSc55::Activate(const double requested_sample_rate,
                         [[maybe_unused]] const uint32_t min_frame_count,
                         const uint32_t max_frame_count)
{
	log("Activate: requested_sample_rate: %g, min_frame_count: %d, max_frame_count: %d",
	    requested_sample_rate,
	    min_frame_count,
	    max_frame_count);

#ifdef NUKED_SC55_MULTI
	if (!tl_switch_worker) { // (a host call; the switch thread's own Activate() must not wait for itself)
		JoinSwitch();
		switch_events.clear(); // MIDI kept for a switch that Activate() has completed is gone with the old units
		switch_carry.clear();
		switch_event_bytes = 0;
	}
	// A model chosen while the plug-in was inactive (a state loaded before activation): switch first, the new model's
	// units then boot below (once)
	if (entry_request.load() != entry_active.load()) {
		last_sample_rate = 0.0;
		SwitchEntry();
	}
#endif
	if (!emu_ok) {
		return false;
	}
	std::lock_guard units_lock(units_mx); // the GUI does not read units while they are (re)booted
	lcd_ready = false;
	StopWarmer(); // no background access while (re)booting
	disp_pace = get_env_var("NUKED_SC55_NO_DISPPACE") != "1";
	disp_pending.clear();
	disp_pending.reserve(kDispMax);

	// Speed up the devices' bootup delay
	const size_t num_steps = (model == Model::Sc55mk2_v1_01) ? 9'500'000
	                                                         : 700'000;

#ifdef NUKED_SC55_ENGINE_88PRO
	(void)num_steps;
	// Boot all SC-88 Pro units identically, set the selected tone map on their
	// panels (survives GS resets like on the hardware) and measure the DC offset.
	// Unit 0 boots now; with embedded ROMs the other units (asleep anyway) boot in the
	// background, in parallel. Waking or warming a unit waits until it has booted.
	JoinBootThreads();
	for (auto& inst : instances) inst.booted->store(false, std::memory_order_relaxed);
	last_sample_rate = requested_sample_rate; // a device or model switch activates again
	last_max_frames  = max_frame_count;
	if (IsLa()) { // the device chosen in the SETUP menu; without its ROM set the first one that is there
		int la = std::clamp(la_device.load(), 0, kLaDevices - 1);
		for (const int d : {la, 3, 2, 1, 0})
			if (la_have[d]) { la = d; break; }
		la_device = la;
		la_active = la;
		// the CM-64 unit has 64 voices (CM-32L + CM-32P): the limit and the router follow the device
		if (const int per_unit = LaPartialsFor(la); per_unit != partials_per_instance) {
			const int units = (max_voices.load() + partials_per_instance - 1) / partials_per_instance; // keeps the number of units
			partials_per_instance = per_unit;
			max_voices = std::min(units * per_unit, per_unit * NumInstances());
		}
		if (const int pending = la_pending_voices.exchange(-1); pending >= 0) // loaded with a state (device and limit belong together)
			max_voices = std::clamp(pending, 1, partials_per_instance * NumInstances());
		router.SetCapacity(partials_per_instance);
		applied_buttons = 0;
	}
#ifdef NUKED_SC55_EMBED_ROMS
	// Sleeping units may boot in the background (awake ones are rendered right away), so that Activate() returns after
	// the booting of unit 0. The audio thread then waits in Wake() for a unit that is needed before its boot has finished,
	// which is a dropout of up to the boot time right after a re-activation (measured: 0.3-3.8 s). If every unit can boot
	// on a core of its own (the worker pool has a thread for each), all units boot in parallel inside Activate() instead:
	// that takes about as long as booting unit 0 alone, and nothing is left to wait for. The result is the same.
	const int boot_cores = std::min(NumInstances(), static_cast<int>(std::thread::hardware_concurrency()) - 1);
	const bool background_boot = get_env_var("NUKED_SC55_NO_BGBOOT") != "1" && dynamic_instances && boot_cores < NumInstances();
#else
	const bool background_boot = false; // ROM scan from files is not thread-safe
#endif
	if (background_boot) {
		// The sleeping units start booting at the end of Activate(), once they have been put to
		// sleep: from then on only their boot thread touches them until `booted` is set (issue #63).
		for (int i = 0; i < min_active; ++i) { // the units that stay awake: now
			if (!E88BootUnit(i)) return false;
			instances[i].booted->store(true, std::memory_order_release);
		}
	} else {
		std::atomic<bool> boot_failed{false};
#ifdef NUKED_SC55_EMBED_ROMS
		// The units boot in parallel on threads of their own at normal priority, the calling thread boots one of them.
		// (Not on the worker pool: its threads run at audio priority and would starve the audio threads of the host and
		// of other plug-ins for the seconds the boots take.)
		std::vector<std::thread> boot_pool;
		for (int i = 1; i < NumInstances(); ++i)
			boot_pool.emplace_back([&, i] { if (!E88BootUnit(i)) boot_failed = true; });
		if (!E88BootUnit(0)) boot_failed = true;
		for (auto& t : boot_pool) t.join();
#else
		for (int i = 0; i < NumInstances(); ++i) if (!E88BootUnit(i)) boot_failed = true;
#endif
		if (boot_failed) return false;
		for (auto& inst : instances) inst.booted->store(true, std::memory_order_release);
	}
#else
	// Boot all instances identically (in parallel). Identical boot makes
	// all instances' LFOs, chorus and reverb run in lock-step, so the summed
	// effects behave like the effects of a single unit.
	const auto boot_unit = [&](int i) {
		auto& inst = instances[i];
		if (power_on) inst.emu->CopyStateFrom(*power_on); // re-activation: as after power-on (issue #63)
		inst.emu->SetSampleCallback(MCU_DefaultSampleCallback, nullptr);
		inst.emu->Reset();
		inst.emu->GetPCM().enable_oversampling = false;
		inst.emu->PostSystemReset(EMU_SystemReset::GS_RESET);
		for (size_t s = 0; s < num_steps; s++) {
			MCU_Step(inst.emu->GetMCU());
		}
		inst.buf_l.clear();
		inst.buf_r.clear();
		inst.read_pos = 0;
		inst.queue.clear();
		inst.queue.reserve(1024);
		inst.uart_wait.clear();
		inst.uart_wait_pos = 0;
		inst.buf_l.reserve(1 << 16);
		inst.buf_r.reserve(1 << 16);
		inst.emu->SetSampleCallback(NukedSc55::ReceiveSample, &inst);

		// Every emulated unit outputs a constant DC offset (1/32 FS) when
		// idle. Summing N units would multiply it, so measure it once after
		// boot and cancel it on all instances except the first one -- the
		// mix then equals a single unit (incl. its offset) at low polyphony.
		while (inst.buf_l.size() < 2048) {
			MCU_Step(inst.emu->GetMCU());
		}
		double sl = 0.0, sr = 0.0;
		for (size_t f = 1024; f < 2048; ++f) {
			sl += inst.buf_l[f];
			sr += inst.buf_r[f];
		}
		inst.dc_l = (i == 0) ? 0.0f : static_cast<float>(sl / 1024.0);
		inst.dc_r = (i == 0) ? 0.0f : static_cast<float>(sr / 1024.0);
		boot_dc_l = static_cast<float>(sl / 1024.0);
		boot_dc_r = static_cast<float>(sr / 1024.0);
		inst.buf_l.clear();
		inst.buf_r.clear();
	};
	if (!clone_units) {
		pool.Run(NumInstances(), boot_unit); // every unit boots by itself (reference path)
	} else {
		// Boot unit 0 once and give all other units an exact copy of its state: they would
		// reach exactly this state by booting themselves (identical ROMs, identical boot).
		boot_unit(0);
		for (int i = 1; i < NumInstances(); ++i) {
			auto& inst = instances[i];
			inst.emu->CopyStateFrom(*instances[0].emu);
			inst.emu->SetSampleCallback(NukedSc55::ReceiveSample, &inst);
			inst.buf_l.clear();
			inst.buf_r.clear();
			inst.read_pos = 0;
			inst.queue.clear();
			inst.queue.reserve(1024);
			inst.uart_wait.clear();
			inst.uart_wait_pos = 0;
			inst.buf_l.reserve(1 << 16);
			inst.buf_r.reserve(1 << 16);
			inst.dc_l = boot_dc_l; // same state -> same idle offset
			inst.dc_r = boot_dc_r;
		}
	}
#endif
	router.Init(NumInstances());
	router.SetCapacity(partials_per_instance);
	router.SetPacking(dynamic_instances);
	router.SetTrackSystemMode(HasSystemMode());
	state_log.SetTrackSystemMode(HasSystemMode());
	router.SetXgOnResets(XgOnResets());
	state_log.SetXgOnResets(XgOnResets());
	router.SetWakeHandler([this]() {
		for (int i = 0; i < router.Allowed(); ++i) {
			if (!instances[i].awake) {
				Wake(i);
				return true;
			}
		}
		return false;
	});
	midi_bytes.clear();
	midi_bytes.reserve(1 << 16);

	// All instances were booted identically. With dynamic management only
	// `min_active` stay awake; the rest sleep (cost no CPU) until needed.
	state_log.Clear();
	wakes = sleeps = 0;
	for (int i = 0; i < NumInstances(); ++i) {
		instances[i].awake         = true;
		instances[i].silent_frames = 0;
		instances[i].warming->store(0);
		if (dynamic_instances && i >= min_active) {
			Sleep(i);
		}
	}
	sleeps = 0;
	render_frame_count = 0;
	held_events.clear();
	script_steps.clear();
	hold_until = 0;
	warmer_next_frame  = 0;
#ifdef NUKED_SC55_ENGINE_88PRO
	if (Is8850()) {
		dot_pages = {};
		dot_page  = 0;
		DotShow(false);
	}
	if (background_boot) {
		for (int i = min_active; i < NumInstances(); ++i) {
			boot_threads.emplace_back([this, i] {
				E88BootUnit(i);
				instances[i].booted->store(true, std::memory_order_release);
			});
		}
	}
#endif
	if (dynamic_instances) StartWarmer();
	ui_awake_mask = 1; // until the first block: the units of the last activation are gone
	lcd_ready = true;

#ifdef NUKED_SC55_ENGINE_88PRO
	render_sample_rate_hz = emu88_get_device_samplerate(instances[0].ctx);
	last_tone_map         = tone_map.load();
#else
	auto& emu = instances[0].emu;

	render_sample_rate_hz = PCM_GetOutputFrequency(emu->GetPCM());
#endif
	// An instance may sleep after 2 s of silence (covers reverb tails)
	sleep_after_frames = static_cast<uint32_t>(render_sample_rate_hz * 1.0);

	log("render_sample_rate_hz: %g", render_sample_rate_hz);

	if (resampler) { // re-activation: a new resampler for the new rate, no leftovers of the old stream
		speex_resampler_destroy(resampler);
		resampler = nullptr;
	}
	render_buf[0].clear();
	render_buf[1].clear();
	if (requested_sample_rate != render_sample_rate_hz) {
		do_resample = true;

		output_sample_rate_hz = requested_sample_rate;

		// Initialise Speex resampler
		resample_ratio = render_sample_rate_hz / output_sample_rate_hz;

		const spx_uint32_t in_rate_hz = static_cast<int>(render_sample_rate_hz);
		const spx_uint32_t out_rate_hz = static_cast<int>(output_sample_rate_hz);

		constexpr auto NumChannels = 2; // always stereo
		constexpr auto ResampleQuality = SPEEX_RESAMPLER_QUALITY_DESKTOP;

		resampler = speex_resampler_init(NumChannels,
		                                 in_rate_hz,
		                                 out_rate_hz,
		                                 ResampleQuality,
		                                 nullptr);

		speex_resampler_set_rate(resampler, in_rate_hz, out_rate_hz);
		speex_resampler_skip_zeros(resampler);

		const auto max_render_buf_size = static_cast<size_t>(
		        static_cast<double>(max_frame_count) * resample_ratio * 1.10f);

		render_buf[0].reserve(max_render_buf_size);
		render_buf[1].reserve(max_render_buf_size);

	} else {
		do_resample = false;

		output_sample_rate_hz = render_sample_rate_hz;
		resample_ratio        = 1.0;

		render_buf[0].reserve(max_frame_count);
		render_buf[1].reserve(max_frame_count);
	}

	log("do_resample: %s", do_resample ? "true" : "false");
	log("output_sample_rate_hz: %g", output_sample_rate_hz);
	log("resample_ratio: %g", resample_ratio);

	return true;
}

clap_process_status NukedSc55::Process(const clap_process_t* process)
{
#ifdef NUKED_SC55_MULTI
	// Model switch ("Model" list, state or INI): the new model boots on switch_thread, not in the host's audio thread
	// (up to 5 s for the SC-8850). Until it is there the plug-in is silent and the MIDI of those blocks waits.
	if (switch_busy.load(std::memory_order_acquire)) {
		StashSwitchEvents(process);
		return CLAP_PROCESS_CONTINUE;
	}
	if (switch_thread.joinable()) {
		JoinSwitch();
		// the units are booted now (Activate() cleared held_events): first the MIDI state of the old model (programs,
		// volumes, ... as the host sent them; the new model starts from power-on), then the MIDI that came meanwhile
		const uint64_t carry_end = QueueCarriedState();
		for (auto& e : switch_events) {
			e.frame = carry_end;
			held_events.push_back(std::move(e));
		}
		switch_events.clear();
		switch_event_bytes = 0;
	} else if (entry_request.load() != entry_active.load() && emu_ok && !instances.empty()) {
		switch_busy.store(true, std::memory_order_release);
		switch_thread = std::thread([this] {
			tl_switch_worker = true;
			SwitchEntry();
			switch_busy.store(false, std::memory_order_release);
		});
		StashSwitchEvents(process);
		return CLAP_PROCESS_CONTINUE;
	}
#endif
	if (!emu_ok || instances.empty()) {
		return CLAP_PROCESS_ERROR;
	}

	assert(process->audio_outputs_count == 1);
	assert(process->audio_inputs_count == 0);

#ifdef NUKED_SC55_ENGINE_88PRO
	if (IsLa() && la_device.load() != la_active.load()) LaSwitchDevice(); // SETUP menu "Device"
#endif
	const uint32_t num_frames = process->frames_count;
	const uint32_t num_events = process->in_events->size(process->in_events);
	log("--- num_frames: %d, num_events: %d", num_frames, num_events);

	// Route the whole block first. Event timestamps are converted to
	// render-rate frame offsets; each instance receives its own timed queue
	// and renders the block independently (in parallel).
	const auto num_render_frames = static_cast<uint32_t>(
	        static_cast<double>(num_frames) * resample_ratio);

	MeasureLoad();

	// Setup-menu limit: number of instances that may get new notes
	{
		const int cap     = partials_per_instance;
		const int allowed = (max_voices.load(std::memory_order_relaxed) + cap - 1) / cap;
		router.SetAllowed(allowed);
	}
	HandleUiCommands();
	if (HasPanel55()) {
		// Front panel of unit 0: edits of the last block passed on, MUTE flags, GUI input
		E55PanelPump();
		E55PanelInput();
	}
#ifdef NUKED_SC55_ENGINE_88PRO
	if (Is8850()) {
		// Front panel of unit 0: GUI input, edits passed on to the other units, MUTE / SOLO
		E88PanelInput();
		E88SyncPump(instances[0], true, render_frame_count);
		E88PanelMutes();
		E88MapShown();
	} else if (Is88()) {
		// Front panel of unit 0: edits of the last block passed on, GUI input, ALL + MUTE
		E88EditPump();
		E88PanelTune();
		E88PanelInput();
		E88PanelMutes();
	} else if (Is8820()) {
		// Front panel of unit 0: INST MAP / PREVIEW from the GUI; the map shown is adopted for all units
		E8820PanelInput();
		// Pro interface: edits from the part display / buttons to all units, part parameters for the display
		E8820SendUiMidi();
		if (ui_style.load(std::memory_order_relaxed) != 0) E8820ReadParts(); // Pro and SC-D70 show part data
	} else if (IsLa()) {
		// MT-32 switches and SELECT from the GUI: pressed on all units alike (they stay identical)
		LaPanelInput();
	} else if (Is88Pro()) {
		// Front panel of unit 0: edits of the last block passed on, GUI input
		E88EditPump();
		E88PanelTune();
		E88PanelInput();
	}
	{   // PREVIEW: note of the selected part while the button is held
		const int pv = ui_preview.exchange(0);
		if ((pv == 1 || pv == 2) && preview_ch >= 0) {
			InjectShort(static_cast<uint8_t>(0x80 | preview_ch), static_cast<uint8_t>(preview_key), 0,
			            static_cast<uint16_t>(preview_port));
			preview_ch = preview_key = -1;
		}
		if (pv == 1) {
			int part = ui_preview_part.load();
			if (Is8850() && part < 0 && !instances.empty() && instances[0].ctx) { // part shown on unit 0's panel
				uint8_t cur = 0;
				emu88_peek_work_ram(instances[0].ctx, kRam8850CurPart, &cur, 1);
				part = cur;
			}
			part         = std::clamp(part, 0, NumParts() - 1); // SC-8820: part A01
			preview_ch   = part % 16;
			preview_port = part / 16;
			preview_key  = std::clamp(preview_note.load(), 0, 127);
			InjectShort(static_cast<uint8_t>(0x90 | preview_ch), static_cast<uint8_t>(preview_key), 100,
			            static_cast<uint16_t>(preview_port));
		}
		// MUTE: newly muted parts fall silent at once (All Sound Off); new notes are dropped
		const uint64_t mutes = mute_mask.load();
		for (int part = 0; part < NumParts(); ++part)
			if ((mutes & ~applied_mutes) & (uint64_t{1} << part))
				InjectShort(static_cast<uint8_t>(0xB0 | (part % 16)), 120, 0, static_cast<uint16_t>(part / 16));
		applied_mutes = mutes;
	}
	{
		const int map = tone_map.load();
		if (Is8850()) {
		// SC-8850: the map is a per-part setting (Bank Select LSB, 1 = SC-55, 2 = SC-88, 3 = SC-88 Pro,
		// 0 = SC-8850): send it for every part with the tracked bank / program
		// A menu pick while the panel's INST MAP has made the parts differ sends the map again (Issue #133)
		if (map_reapply.exchange(false) && !instances.empty()) instances[0].applied_map = -1;
		if (!instances.empty() && instances[0].applied_map != map) {
			map_ref.fill(-1); // baseline is read again once the firmware has the map
			ui_map_mixed.store(false, std::memory_order_relaxed);
			map_probe_pending = true;
			map_probe_at      = render_frame_count + static_cast<uint64_t>(render_sample_rate_hz * 0.6);
			// (sleeping units get the map with the replay; one may be synced in the background now)
			for (auto& inst : instances)
				if (inst.awake) inst.applied_map = map;
			const uint8_t lsb = static_cast<uint8_t>((map + 1) & 3);
			for (int part = 0; part < NumParts(); ++part) {
				const auto& up = ui_parts[part];
				const uint8_t c = static_cast<uint8_t>(part % 16);
				const uint16_t port = static_cast<uint16_t>(part / 16);
				InjectShort(static_cast<uint8_t>(0xB0 | c), 0, up.bank.load(), port);
				InjectShort(static_cast<uint8_t>(0xB0 | c), 32, lsb, port);
				InjectShort(static_cast<uint8_t>(0xC0 | c), up.prog.load(), 0, port);
			}
		}
		}
		for (auto& inst : instances) {
			if (inst.awake && inst.ctx && inst.seq_len == 0 && inst.applied_map != map)
				E88StartMapSequence(inst, map);
		}
	}
#endif

	// Events of this block: held events that are due, then the host's (held back
	// themselves while a reset from the SETUP menu is running or older ones wait)
	block_events.clear();
	held_events.reserve(held_events.size() + num_events); // no reallocation below (pointers)
	size_t released = 0;
	for (; released < held_events.size(); ++released) {
		auto& h = held_events[released];
		if (h.frame >= render_frame_count + num_render_frames) break;
		// An event held in the block where the hold ends (its frame is before this block) is due at once:
		// a negative offset would wrap to ~4 billion frames and the unit would emulate for ever (seen with
		// an XG file whose XG System On is followed closely by notes)
		const auto offset = static_cast<uint32_t>(h.frame > render_frame_count ? h.frame - render_frame_count : 0);
		if (h.midi.header.type == CLAP_EVENT_MIDI_SYSEX) {
			h.sysex.buffer = h.bytes.data();
			block_events.push_back({&h.sysex.header, offset});
		} else {
			block_events.push_back({&h.midi.header, offset});
		}
	}
	for (uint32_t i = 0; i < num_events; ++i) {
		const auto event = process->in_events->get(process->in_events, i);
		auto frame = static_cast<uint32_t>(
		        static_cast<double>(event->time) * resample_ratio);
		if (num_render_frames > 0) {
			frame = std::min(frame, num_render_frames - 1);
		}
		const bool midi = event->space_id == CLAP_CORE_EVENT_SPACE_ID &&
		                  (event->type == CLAP_EVENT_MIDI || event->type == CLAP_EVENT_MIDI_SYSEX);
		if (midi && (released < held_events.size() || render_frame_count + frame < hold_until)) {
			HeldEvent h{std::max(render_frame_count + frame, hold_until), {}, {}, {}};
			if (event->type == CLAP_EVENT_MIDI_SYSEX) {
				h.sysex = *reinterpret_cast<const clap_event_midi_sysex_t*>(event);
				h.bytes.assign(h.sysex.buffer, h.sysex.buffer + h.sysex.size);
				h.midi.header.type = CLAP_EVENT_MIDI_SYSEX; // marker
			} else {
				h.midi = *reinterpret_cast<const clap_event_midi_t*>(event);
			}
			held_events.push_back(std::move(h));
			continue;
		}
		block_events.push_back({event, frame});
	}

	if (dynamic_instances) {
		int note_ons = 0;
		for (const auto& [ev, frame] : block_events) {
			if (ev->space_id == CLAP_CORE_EVENT_SPACE_ID &&
			    ev->type == CLAP_EVENT_MIDI) {
				const auto m = reinterpret_cast<const clap_event_midi_t*>(ev);
				if ((m->data[0] & 0xf0) == 0x90 && m->data[2] != 0) {
					++note_ons;
				}
			}
		}
		ManageInstances(note_ons);
	}
	for (const auto& [event, frame] : block_events) {
#ifdef NUKED_SC55_MULTI
		injecting = (event->flags & kCarryFlag) != 0; // MIDI state carried over a model switch: like panel actions
#endif
		ProcessEvent(event, frame);
#ifdef NUKED_SC55_MULTI
		injecting = false;
#endif
	}
	held_events.erase(held_events.begin(), held_events.begin() + static_cast<std::ptrdiff_t>(released));

	RenderAudio(num_render_frames);
	midi_bytes.clear(); // all queued events have been consumed
	render_frame_count += num_render_frames;
	if (dynamic_instances) ScheduleWarming();
#ifdef NUKED_SC55_ENGINE_88PRO
	if (Is8850() && dot_until != 0 && render_frame_count >= dot_until) DotShow(false);
#endif

	// Publish display data
	{
		int voices = 0;
		for (int i = 0; i < NumInstances(); ++i) {
			voices += SoundingPartials(i);
		}
		ui_voices.store(voices, std::memory_order_relaxed);
		uint64_t mask = 0;
		for (int i = 0; i < NumInstances(); ++i)
			if (instances[i].awake) mask |= uint64_t{1} << i;
		ui_awake_mask.store(mask, std::memory_order_relaxed);
#ifdef NUKED_SC55_ENGINE_88PRO
		if (IsLa())
			ui_awake.store(std::min(NumAwake(), router.Allowed()), std::memory_order_relaxed); // all run; shown: in use
		else
#endif
			ui_awake.store(NumAwake(), std::memory_order_relaxed);
		for (int ch = 0; ch < NumParts(); ++ch) {
			ui_parts[ch].rhythm.store(router.IsRhythm(ch), std::memory_order_relaxed);
		}
	}

	auto out_left  = process->audio_outputs[0].data32[0];
	auto out_right = process->audio_outputs[0].data32[1];

	if (do_resample) {
		ResampleAndPublishFrames(num_frames, out_left, out_right);

	} else {
		assert(out_left && out_right);

		assert(render_buf.size() == 2);
		assert(render_buf[0].size() >= num_frames);
		assert(render_buf[1].size() >= num_frames);

		for (size_t i = 0; i < num_frames; ++i) {
			out_left[i]  = render_buf[0][i];
			out_right[i] = render_buf[1][i];
		}

		render_buf[0].clear();
		render_buf[1].clear();
	}

	{   // GAIN knob: analog-style output level after the emulation, ramped over the block
		// SC-55: ALL + MUTE on the panel silences the whole module (unit 0 mutes itself)
		const float target = (HasPanel55() && all_mute55) ? 0.0f : GainFactor(gain_db.load(std::memory_order_relaxed));
		if (applied_gain < 0.0f) applied_gain = target; // first block: no ramp
		const float step = (target - applied_gain) / static_cast<float>(std::max<uint32_t>(1, num_frames));
		for (uint32_t i = 0; i < num_frames; ++i) {
			const float g = (step == 0.0f) ? target : applied_gain + step * static_cast<float>(i + 1);
			out_left[i] *= g;
			out_right[i] *= g;
		}
		applied_gain = target;
	}
#ifdef NUKED_SC55_ENGINE_88PRO
	if (Is8820()) { // SC-D70 panel: output level meters (the GUI takes the value and resets it)
		float pl = 0.0f, pr = 0.0f;
		for (uint32_t i = 0; i < num_frames; ++i) {
			pl = std::max(pl, std::abs(out_left[i]));
			pr = std::max(pr, std::abs(out_right[i]));
		}
		if (pl > ui_peak[0].load(std::memory_order_relaxed)) ui_peak[0].store(pl, std::memory_order_relaxed);
		if (pr > ui_peak[1].load(std::memory_order_relaxed)) ui_peak[1].store(pr, std::memory_order_relaxed);
	}
#endif

	return CLAP_PROCESS_CONTINUE;
}

bool NukedSc55::LoadState([[maybe_unused]] const clap_istream_t* stream)
{
	if (!emu_ok) {
		return false;
	}

	char buf[kStateSize + 128] = {};
	size_t got = 0;
	while (got < sizeof(buf) - 1) {
		const int64_t r = stream->read(stream, buf + got, sizeof(buf) - 1 - got);
		if (r <= 0) break;
		got += static_cast<size_t>(r);
	}
	return ParseState(buf);
}

bool NukedSc55::SaveState([[maybe_unused]] const clap_ostream_t* stream)
{
	if (!emu_ok) {
		return 0;
	}

	char buf[kStateSize];
	const int n = StateString(buf, sizeof(buf));
	int64_t done = 0;
	while (done < n) {
		const int64_t w = stream->write(stream, buf + done, static_cast<uint64_t>(n - done));
		if (w <= 0) return false;
		done += w;
	}
	return true;
}

// Settings only (CLAP state and VST2 chunk): "NSC55P1 max_voices=<n> ..."
// State of the plug-in. Single-model builds: one line "NSC55P1 ..." (ModelStateString). Multi plug-in: "NSC55P2 model=<key>",
// then one line "<key> NSC55P1 ..." per model that has settings (the running one and those that ran before).
int NukedSc55::StateString(char* buf, const size_t size) const
{
#ifdef NUKED_SC55_MULTI
	std::lock_guard lock(entry_mx);
	const int active = entry_active.load();
	std::string out  = std::string("NSC55P2 model=") + EntryKey(entry_request.load());
	for (int e = 0; e < kNumEntries; ++e) {
		char line[256];
		if (e == active) {
			if (ModelStateString(line, sizeof(line)) <= 0) continue;
		} else if (entry_state[e].empty()) {
			continue;
		} else {
			std::snprintf(line, sizeof(line), "%s", entry_state[e].c_str());
		}
		out += '\n';
		out += EntryKey(e);
		out += ' ';
		out += line;
	}
	if (size == 0) return 0;
	const size_t n = std::min(out.size(), size - 1);
	std::memcpy(buf, out.data(), n);
	buf[n] = 0;
	return static_cast<int>(n);
#else
	return ModelStateString(buf, size);
#endif
}

bool NukedSc55::ParseState(const char* buf)
{
#ifdef NUKED_SC55_MULTI
	if (std::strncmp(buf, "NSC55P2 model=", 14) != 0) return false; // (states of the single-model plug-ins: other IDs)
	int want = -1;
	for (int e = 0; e < kNumEntries; ++e) {
		const size_t k = std::strlen(EntryKey(e));
		if (std::strncmp(buf + 14, EntryKey(e), k) == 0 && (buf[14 + k] == '\n' || buf[14 + k] == 0)) want = e;
	}
	std::array<std::string, kNumEntries> saved;
	for (const char* line = std::strchr(buf, '\n'); line; line = std::strchr(line + 1, '\n')) {
		const char* end = std::strchr(line + 1, '\n');
		const std::string l(line + 1, end ? end : line + 1 + std::strlen(line + 1));
		for (int e = 0; e < kNumEntries; ++e) {
			const std::string key = std::string(EntryKey(e)) + ' ';
			if (l.compare(0, key.size(), key) == 0) saved[e] = l.substr(key.size());
		}
	}
	if (!EntryAvailable(want)) want = entry_request.load(); // its ROMs are gone: stay on the model chosen at Init
	std::lock_guard lock(entry_mx);
	const int active = entry_active.load();
	for (int e = 0; e < kNumEntries; ++e)
		if (e != active) entry_state[e] = saved[e];
	if (want == active) {
		if (!saved[active].empty()) ModelParseState(saved[active].c_str());
	} else {
		// the running model gets the loaded settings too (a model that was not saved: its defaults next time);
		// the switch keeps them instead of saving the running ones
		entry_state[active] = saved[active];
		entry_keep_saved    = true;
		entry_request       = want; // switched at the next block (or by Activate)
	}
	return true;
#else
	return ModelParseState(buf);
#endif
}

int NukedSc55::ModelStateString(char* buf, const size_t size) const
{
	const int gain = static_cast<int>(std::lround(gain_db.load() * 10.0f));
	int n = 0;
#if defined(NUKED_SC55_ENGINE_88PRO)
	if (Is8820() && kMulti) {
		// Multi plug-in: the SC-8820 panel only, no interface style (issue #142)
		n = std::snprintf(buf, size, "NSC55P1 max_voices=%d map=%d gain=%d", max_voices.load(), tone_map.load(), gain);
	} else if (Is8820()) {
		// INST MAP (all parts) is the one panel setting; synchronised on all units, kept here
		n = std::snprintf(buf, size, "NSC55P1 max_voices=%d map=%d gain=%d style=%d", max_voices.load(),
		                  tone_map.load(), gain, ui_style.load());
	} else if (Is8850() || Is88()) {
		// SC-8850: INST MAP (all parts) is the one panel setting; synchronised on all units, kept here.
		// SC-88: the tone map for all parts (SETUP menu) is kept here; the panel's own settings live in the firmware
		n = std::snprintf(buf, size, "NSC55P1 max_voices=%d map=%d gain=%d", max_voices.load(), tone_map.load(), gain);
	} else if (IsLa() && kMulti) { // (multi plug-in: the device is the model entry)
		n = std::snprintf(buf, size, "NSC55P1 max_voices=%d gain=%d", max_voices.load(), gain);
	} else if (IsLa()) {
		n = std::snprintf(buf, size, "NSC55P1 max_voices=%d gain=%d dev=%d", max_voices.load(), gain, la_device.load());
	} else if (Is55E()) {
		n = std::snprintf(buf, size, "NSC55P1 max_voices=%d gain=%d", max_voices.load(), gain);
	} else {
		n = std::snprintf(buf, size, "NSC55P1 max_voices=%d map=%d gain=%d pnote=%d", max_voices.load(),
		                  tone_map.load(), gain, preview_note.load());
	}
#else
	n = std::snprintf(buf, size, "NSC55P1 max_voices=%d gain=%d", max_voices.load(), gain);
#endif
	if (n < 0 || static_cast<size_t>(n) >= size) return static_cast<int>(size > 0 ? size - 1 : 0); // (truncated)
	if (HasSystemMode()) n += std::snprintf(buf + n, size - n, " smode=%d", system_mode.load());
	return std::clamp(n, 0, static_cast<int>(size > 0 ? size - 1 : 0));
}

bool NukedSc55::ModelParseState(const char* buf)
{
	int v = 0;
	if (std::sscanf(buf, "NSC55P1 max_voices=%d", &v) != 1) return false;
	SetMaxVoices(v);
#ifdef NUKED_SC55_ENGINE_88PRO
	if (const char* m = std::strstr(buf, "map="); (HasToneMap() || Is8850() || Is88()) && m && m[4] >= '0' &&
	                                                    m[4] <= (MaxToneMap() + '0')) {
		tone_map = m[4] - '0';
	}
	if (const char* m = std::strstr(buf, "gain="); m) {
		gain_db = std::clamp(std::atoi(m + 5) / 10.0f, kGainMinDb, kGainMaxDb);
	} else if (const char* v = std::strstr(buf, "vol="); v) {
		gain_db = GainFromLegacyVolume(std::atoi(v + 4));
	}
	if (const char* m = std::strstr(buf, "pnote="); m) preview_note = std::clamp(std::atoi(m + 6), 0, 127);
	if (const char* m = std::strstr(buf, "style="); Is8820() && !kMulti && m)
		ui_style = std::clamp(std::atoi(m + 6), 1, kNumStyles8820 - 1); // 0 (Basic, issue #87) -> SC-8820
	// device: switched (units booted again) at the next block; without its ROMs the default applies.
	// Multi plug-in: the device is the model entry (mt32_1 / mt32_2 / cm32l), not a setting
	if (const char* m = std::strstr(buf, "dev="); IsLa() && !kMulti && m && m[4] >= '0' && m[4] < '0' + kLaDevices && la_have[m[4] - '0']) {
		// a device change takes the voice limit of the state along: it applies to that device, once Activate() has booted it
		if (m[4] - '0' != la_active.load()) la_pending_voices = v;
		la_device = m[4] - '0';
	}
#else
	if (const char* m = std::strstr(buf, "gain="); m) // older states: no GAIN = 0 dB
		gain_db = std::clamp(std::atoi(m + 5) / 10.0f, kGainMinDb, kGainMaxDb);
#endif
	// SETUP menu marks only; loading sends nothing (start-up stays as it is)
	if (const char* m = std::strstr(buf, "smode="); HasSystemMode() && m && m[6] >= '0' && m[6] <= '1')
		system_mode = m[6] - '0';
	return true;
}

void NukedSc55::Flush(const clap_input_events_t* in,
                      [[maybe_unused]] const clap_output_events_t* out)
{
	if (!emu_ok) {
		return;
	}

	log("Flush");

	const uint32_t num_events = in->size(in);

	// Process events sent to our plugin from the host.
	for (uint32_t event_index = 0; event_index < num_events; ++event_index) {
		ProcessEvent(in->get(in, event_index), 0);
	}
}

void NukedSc55::PublishFrame(const float left, const float right)
{
	render_buf[0].emplace_back(left);
	render_buf[1].emplace_back(right);
}

constexpr uint8_t NoteOff         = 0x80;
constexpr uint8_t NoteOn          = 0x90;
constexpr uint8_t PolyKeyPressure = 0xa0;
constexpr uint8_t ControlChange   = 0xb0;
constexpr uint8_t ProgramChange   = 0xc0;
constexpr uint8_t ChannelPressure = 0xd0;
constexpr uint8_t PitchBend       = 0xe0;

[[maybe_unused]] static const char* status_to_string(const uint8_t status)
{
	switch (status) {
	case NoteOff: return "NoteOff"; break;
	case NoteOn: return "NoteOn"; break;
	case PolyKeyPressure: return "PolyKeyPressure"; break;
	case ControlChange: return "ControlChange"; break;
	case ProgramChange: return "ProgramChange"; break;
	case ChannelPressure: return "ChannelPressure"; break;
	case PitchBend: return "PitchBend"; break;
	default: return "unknown";
	}
}

[[maybe_unused]] static void log_midi_message(const clap_event_midi_t* event)
{
	const uint8_t status = static_cast<uint8_t>(event->data[0] & 0xf0U);

	// 3-byte messages
	switch (status) {
	case NoteOff:
	case NoteOn:
	case PolyKeyPressure:
	case ControlChange:
	case PitchBend:
		log("MIDI event: %02x %02x %02x | Ch %d, %s",
		    event->data[0],
		    event->data[1],
		    event->data[2],
		    0, // channel,
		    status_to_string(status));
		break;

	default:
		log("MIDI event: %02x %02x    | Ch %d, %s",
		    event->data[0],
		    event->data[1],
		    0, // channel,
		    status_to_string(status));
	}
}

void NukedSc55::QueueMidi(const PolyRouter::Mask mask, const uint8_t* data,
                          const size_t size, const uint32_t render_frame, const uint8_t port)
{
	const auto offset = static_cast<uint32_t>(midi_bytes.size());
	midi_bytes.insert(midi_bytes.end(), data, data + size);
#ifdef NUKED_SC55_ENGINE_88PRO
	if (Is8820() && (mask & PolyRouter::Mask{1}) && !instances.empty() && instances[0].awake) {
		WireDecay();
		wire_bytes += static_cast<double>(size);
	}
#endif

	for (int i = 0; i < NumInstances(); ++i) {
		if ((mask & (PolyRouter::Mask{1} << i)) && instances[i].awake) {
			instances[i].queue.push_back(
			        {render_frame, offset, static_cast<uint32_t>(size), port});
		}
	}
}

void NukedSc55::ProcessEvent(const clap_event_header_t* event,
                             const uint32_t render_frame)
{
	if (event->space_id == CLAP_CORE_EVENT_SPACE_ID) {

		switch (event->type) {
		case CLAP_EVENT_MIDI: {
			const auto midi_event =
			        reinterpret_cast<const clap_event_midi_t*>(event);

			const auto status = midi_event->data[0] & 0xf0;
			size_t len        = 2;
			switch (status) {
			case NoteOff:
			case NoteOn:
			case PolyKeyPressure:
			case ControlChange:
			case PitchBend: len = 3; break;
			}
			if (midi_event->data[0] >= 0xf0) {
				len = 1; // realtime/system: forward status only
			}

			uint8_t port = 0;
#ifdef NUKED_SC55_ENGINE_88PRO
			if (midi_event->data[0] == 0xf5) { // port select: F5 01 = IN A, F5 02 = IN B (.. F5 04 = IN D)
				// Players with more ports than the device (FSMP: one per 16 channels of a
				// 64-channel file) also send F5 03 / F5 04 to a 2-port device. Ignoring them let
				// the following messages land on whatever port was selected last, so note-offs
				// could reach another part than their note-ons: hanging notes (issue #92).
				// Fold them onto the device's ports instead, so each port always maps to one.
				if (midi_event->data[1] >= 1)
					selected_port = static_cast<uint8_t>((midi_event->data[1] - 1) % NumPorts());
#ifdef NUKED_SC55_MULTI
				// multi plug-in: inputs the model does not have are dropped (issue #142), also when chosen by F5
				if (midi_event->data[1] >= 1 && midi_event->data[1] > NumPorts()) selected_port = kNoPort;
#endif
				break; // not passed on to the device
			}
#ifdef NUKED_SC55_MULTI
			// multi plug-in: always 4 CLAP note ports; those the model does not have are dropped (issue #142)
			if (!injecting && (midi_event->port_index >= NumPorts() || (midi_event->port_index == 0 && selected_port == kNoPort)))
				break;
#endif
			// further CLAP note ports = IN B (C, D); the first one: the port chosen by F5
			// (panel actions name their port directly)
			if (injecting) port = static_cast<uint8_t>(midi_event->port_index % NumPorts());
			else if (midi_event->port_index >= 1 && midi_event->port_index < NumPorts())
				port = static_cast<uint8_t>(midi_event->port_index);
			else port = selected_port;
			if (!injecting && status == NoteOn && midi_event->data[2] != 0 &&
			    (applied_mutes & (uint64_t{1} << (port * 16 + (midi_event->data[0] & 0x0f))))) {
				break; // MUTE: part silenced
			}
			if (Is8850() && !injecting && (status == ControlChange || status == ProgramChange))
				host_change[port * 16 + (midi_event->data[0] & 0x0f)] = render_frame_count + render_frame + 1;
#endif
			const uint8_t* msg_data = midi_event->data; // what follows the translators below (may be a copy with another note)
#ifdef NUKED_SC55_ENGINE_88PRO
			uint8_t xg_note_msg[3];
			if (Is8820() && !injecting && xg.Enabled() && len == 3 &&
			    (status == NoteOn || status == NoteOff || status == PolyKeyPressure)) {
				const uint8_t n = xg.DrumNote(midi_event->data[0] & 0x0f, port, midi_event->data[1]);
				if (n != midi_event->data[1]) { // XG drum note that the GS set has elsewhere
					xg_note_msg[0] = midi_event->data[0];
					xg_note_msg[1] = n;
					xg_note_msg[2] = midi_event->data[2];
					msg_data       = xg_note_msg;
				}
			}
			if (Is8820() && !injecting) ui_midi_in.fetch_add(1, std::memory_order_relaxed);
			if (Is8820() && !injecting && xg.Enabled() && (status == ControlChange || status == ProgramChange)) {
				// XG mode: Bank Select is held back and sent as GS bank / map with the Program Change
				XgTranslate::Out xo;
				xg.Short(midi_event->data, len, port, xo);
				for (int i = 0; i < xo.count; ++i) EmitXg(xo.m[static_cast<size_t>(i)], port, render_frame);
				if (!xo.pass) break; // else the message itself follows the translator's own messages
			}
#endif
			state_log.AddShort(msg_data, port);
			UiTrackShort(msg_data, port);
			const auto mask = router.RouteShort(msg_data, port);
			QueueMidi(mask, msg_data, len, render_frame, port);
#ifdef DEBUG
			log_midi_message(midi_event);
#endif
		} break;

		case CLAP_EVENT_MIDI_SYSEX: {
			const auto sysex_event =
			        reinterpret_cast<const clap_event_midi_sysex*>(event);

			std::span<const uint8_t> msg{sysex_event->buffer, sysex_event->size};
			uint8_t port = 0;
#ifdef NUKED_SC55_ENGINE_88PRO
			if (injecting) port = static_cast<uint8_t>(sysex_event->port_index % NumPorts());
			else if (sysex_event->port_index >= 1 && sysex_event->port_index < NumPorts())
				port = static_cast<uint8_t>(sysex_event->port_index);
			else port = selected_port;
#endif
#ifdef NUKED_SC55_MULTI
			if (!injecting && (sysex_event->port_index >= NumPorts() || port == kNoPort)) break; // see above
			if (port == kNoPort) port = 0; // (panel actions after an F5 to a missing port: IN A)
#endif
#ifdef NUKED_SC55_ENGINE_88PRO
			XgTranslate::Msg xg_sysex; // replacement for an XG message, must outlive msg
			if (Is8820() && !injecting) {
				XgTranslate::Out xo;
				xg.SysEx(msg, port, xo);
				if (!xo.pass) {
					if (xo.count == 0) break; // an XG message the SC-8820 does not understand
					if (!StateLog::IsReset({xo.m[0].b.data(), xo.m[0].n}, XgOnResets())) { // channel messages and settings: no reset follows
						for (int i = 0; i < xo.count; ++i) EmitXg(xo.m[static_cast<size_t>(i)], port, render_frame);
						break;
					}
					xg_sysex = xo.m[0];
					msg      = {xg_sysex.b.data(), xg_sysex.n};
					if (StateLog::IsReset(msg, XgOnResets())) // XG System On became a GS Reset: the firmware needs 0.1 s
						hold_until = std::max(hold_until, render_frame_count + render_frame +
						                                          static_cast<uint64_t>(render_sample_rate_hz * 0.1));
				}
			}
#endif
			// SC-55 v1.21 / MkII firmware has no bitmap display: the SC-8850 graphic data (model 45h,
			// address 20 xx xx, e.g. Bad Apple MIDIs) corrupts its state ("Address Error!" on the LCD
			// after about a minute) and makes playback lag. The text display (10 00 00) stays.
			if (HasPanel55() && IsDisplaySysEx(msg) && msg[5] == 0x20) break;
			if (disp_pace && IsDisplaySysEx(msg)) {
#ifdef NUKED_SC55_ENGINE_88PRO
				if (Is8850()) DotSysEx(msg);
#endif
				if (DispReady()) // nothing waiting: straight to unit 0, sample-accurate
					QueueMidi(PolyRouter::Mask{1}, msg.data(), msg.size(), render_frame, port);
				else
					DispQueue(msg, port);
				break;
			}
#ifdef NUKED_SC55_ENGINE_88PRO
			if (Is8850()) host_change[kMaxParts] = render_frame_count + render_frame + 1;
			if (Is8820()) {
				if (!injecting) ui_midi_in.fetch_add(1, std::memory_order_relaxed);
				TrackGsGm(msg);
			}
#endif
			state_log.AddSysEx(msg, port);
			{
				const bool reset = StateLog::IsReset(msg, XgOnResets());
				if (reset) UiResetParts();
				if (reset) disp_pending.clear(); // pictures sent before a reset are void
				if (const int mode = StateLog::SystemModeOf(msg); mode >= 0 && HasSystemMode())
					system_mode = mode; // System Mode Set from the host: menu mark follows
#ifdef NUKED_SC55_ENGINE_88PRO
				if (Is8850()) {
					if (reset) DotShow(false);
					DotSysEx(msg);
				}
#endif
				// GS part parameter "Pitch Key Shift" (40 1x 16), for the panel display;
				// SC-88 Pro: 50 1x 16 or 40 1x 16 received on IN B = B part (40 1x on IN C/D: C/D)
				if (msg.size() >= 10 && msg[1] == 0x41 && msg[3] == 0x42 && msg[4] == 0x12 &&
				    (msg[5] == 0x40 || (NumPorts() > 1 && msg[5] == 0x50)) &&
				    (msg[6] & 0xf0) == 0x10 && msg[7] == 0x16) {
					const int x    = msg[6] & 0x0f;
					const int part = ((msg[5] == 0x50) ? 16 : port * 16) +
					                 ((x == 0) ? 9 : (x <= 9 ? x - 1 : x));
					ui_parts[part].key_shift = msg[8];
				}
			}
			const auto mask = router.RouteSysEx(msg, port);
			QueueMidi(mask, msg.data(), msg.size(), render_frame, port);

			log("SysEx message, length: %d", sysex_event->size);
		} break;
		}
	}
}

//----------------------------------------------------------------------------
// SC-55 / SC-55mk2 front panel (unit 0)
//----------------------------------------------------------------------------
namespace {
// Parameter memory of the SC-55 v1.21 and SC-55mk2 v1.01 firmware (SRAM, the same layout in
// both, found by comparing it before and after panel edits and GS messages): system
// parameters at the start, GS part block x (40 1x ..) at 0x40 + 0x70 x.
constexpr int kSram55Part = 0x40, kSram55PartSize = 0x70;
struct Sys55 { uint8_t off, a1, a2; }; // offset -> GS 40 a1 a2
constexpr Sys55 kSys55[] = {
	{0x02, 0x00, 0x04}, // MASTER VOLUME (ALL + LEVEL)
	{0x05, 0x00, 0x05}, // MASTER KEY SHIFT (ALL + KEY SHIFT)
	{0x06, 0x00, 0x06}, // MASTER PAN (ALL + PAN)
	{0x2a, 0x01, 0x30}, // REVERB MACRO (system menu), sets the reverb parameters below
	{0x2b, 0x01, 0x31}, {0x2c, 0x01, 0x32}, {0x2d, 0x01, 0x33}, // REVERB CHARACTER, PRE-LPF, LEVEL (ALL + REVERB)
	{0x2e, 0x01, 0x34}, {0x2f, 0x01, 0x35},                     // REVERB TIME, DELAY FEEDBACK
	{0x32, 0x01, 0x38}, // CHORUS MACRO (system menu), sets the chorus parameters below
	{0x33, 0x01, 0x39}, {0x34, 0x01, 0x3a}, {0x35, 0x01, 0x3b}, // CHORUS PRE-LPF, LEVEL (ALL + CHORUS), FEEDBACK
	{0x36, 0x01, 0x3c}, {0x37, 0x01, 0x3d}, {0x38, 0x01, 0x3e}, // CHORUS DELAY, RATE, DEPTH
	{0x39, 0x01, 0x3f},                                         // CHORUS SEND LEVEL TO REVERB
};
constexpr int kSys55Tune = 0x00;    // MASTER TUNE (system menu): 16 bit, the value of 40 00 00..03 (0x400 = 440 Hz)
constexpr int kSys55Reserve = 0x18; // PARTIAL RESERVE of GS blocks 0..15 (part menu) = 40 01 10..1F
constexpr uint8_t kPart55[][2] = { // offset in the block -> GS 40 1x a2
	{0x0c, 0x02}, // Rx. CHANNEL (MIDI CH)
	{0x0e, 0x16}, // PITCH KEY SHIFT
	{0x10, 0x19}, // PART LEVEL
	{0x11, 0x1c}, // PART PANPOT
	{0x12, 0x1a}, {0x13, 0x1b}, // VELOCITY SENSE DEPTH, OFFSET (part menu)
	{0x14, 0x1d}, {0x15, 0x1e}, // KEY RANGE LOW, HIGH (part menu)
	{0x16, 0x21}, // CHORUS SEND
	{0x17, 0x22}, // REVERB SEND
	{0x18, 0x30}, {0x19, 0x31}, {0x1a, 0x32}, {0x1b, 0x33}, // VIBRATO RATE, DEPTH, TVF CUTOFF, RESONANCE (part menu)
	{0x1c, 0x34}, {0x1d, 0x35}, {0x1e, 0x36}, {0x1f, 0x37}, // ATTACK, DECAY, RELEASE, VIBRATO DELAY (part menu)
};
constexpr uint8_t kCtrl55[][2] = { // offset in the block -> GS 40 2x a2 (part menu)
	{0x35, 0x04}, // MOD LFO1 PITCH DEPTH (Mod. Depth)
	{0x3c, 0x10}, // BEND PITCH CONTROL (Bend Range)
};
// Offset 0x0d of the block: bit 7 = POLY (40 1x 13), bits 0-1 = ASSIGN MODE (14),
// bits 5-6 = USE FOR RHYTHM PART (15; bit 4 is set with it) (Part Mode, M/P Mode)
constexpr int kPart55Mode = 0x0d;
constexpr int kPart55Fine = 0x0f; // FINE TUNE, 0x80 = 0 (copied, see E55ApplyRxSwitches)
// Offsets 0x0a / 0x0b of the block: Rx switches of the part (bit -> GS 40 1x a2), 0 = off.
// Bit 1 of 0x0a (Rx NOTE MESSAGE) is the part MUTE, passed on separately.
constexpr uint8_t kRx55A[8] = {0x12, 0x00, 0x07, 0x06, 0x05, 0x04, 0x03, 0x0a};
constexpr uint8_t kRx55B[8] = {0x09, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x11};
constexpr int kPart55Bank = 0x08, kPart55Prog = 0x09; // INSTRUMENT: sent as CC 0 + program change
constexpr int kPart55Flags = 0x0a;                    // bit 1 clear = part muted (MUTE)
constexpr uint8_t kMute55Bit = 0x02;
constexpr uint8_t kLamp55All = 0x40, kLamp55Mute = 0x20; // panel port bits, active low
constexpr double kPanel55Seconds = 0.6; // edits are passed on until this long after the last switch
constexpr uint32_t kBtn55MidiCh = (1u << 8) | (1u << 9);
} // namespace

// System menu Rx switches without a GS parameter (Rx Inst Change, Rx GS Reset, Rx SysEx;
// mk2 also Rx GM On and Rx Function Control): their place in the parameter memory, found
// per firmware by toggling them in the menu. They are copied from unit 0 to the other units,
// as is the part FINE TUNE of the mk2 part menu (its stored form has no simple GS value).
std::span<const uint16_t> NukedSc55::E55RxSwitches() const
{
	static constexpr uint16_t v100[] = {0x4df4, 0x4df5, 0x4df6};
	static constexpr uint16_t v110[] = {0x4df6, 0x4df7, 0x4df8}; // also v1.20, v1.21
	static constexpr uint16_t v200[] = {0x4e66, 0x4e67, 0x4e68};
	static constexpr uint16_t mk2[]  = {0x5c2c, 0x5c2d, 0x5c2e, 0x5c9d, 0x5c9e};
#ifdef NUKED_SC55_ENGINE_88PRO
	if (Is55E()) return e55_mk2 ? std::span<const uint16_t>(mk2) : std::span<const uint16_t>(v110); // v1.21 or mkII v1.01
#endif
	switch (model) {
	case Model::Sc55_v1_00: return v100;
	case Model::Sc55_v1_10:
	case Model::Sc55_v1_20:
	case Model::Sc55_v1_21: return v110;
	case Model::Sc55_v2_00: return v200;
	case Model::Sc55mk2_v1_01: return mk2;
	default: return {};
	}
}

// Parameter memory of unit 0 as the firmware left it (Nuked core: the SRAM itself; 88emu: a copy of the bytes the
// panel code reads, taken now), and single bytes of any unit
const uint8_t* NukedSc55::E55Sram(const int unit)
{
#ifdef NUKED_SC55_ENGINE_88PRO
	const auto ctx = instances[unit].ctx;
	emu88_peek_work_ram(ctx, 0, sram55.data(), 0x700);
	for (const uint16_t a : E55RxSwitches()) emu88_peek_work_ram(ctx, a, sram55.data() + a, 1);
	return sram55.data();
#else
	return instances[unit].emu->GetMCU().sram;
#endif
}

uint8_t NukedSc55::E55Peek(const int unit, const uint16_t addr) const
{
#ifdef NUKED_SC55_ENGINE_88PRO
	uint8_t v = 0;
	emu88_peek_work_ram(instances[unit].ctx, addr, &v, 1);
	return v;
#else
	return instances[unit].emu->GetMCU().sram[addr];
#endif
}

void NukedSc55::E55Poke(const int unit, const uint16_t addr, const uint8_t v)
{
#ifdef NUKED_SC55_ENGINE_88PRO
	emu88_poke_work_ram(instances[unit].ctx, addr, &v, 1);
#else
	instances[unit].emu->GetMCU().sram[addr] = v;
#endif
}

bool NukedSc55::E55HasUnit(const Instance& inst)
{
#ifdef NUKED_SC55_ENGINE_88PRO
	return inst.ctx != nullptr;
#else
	return inst.emu != nullptr;
#endif
}

void NukedSc55::E55ApplyRxSwitches(Instance& inst)
{
	if (!E55HasUnit(inst) || &inst == &instances[0] || !E55HasUnit(instances[0])) return;
	const int u = static_cast<int>(&inst - instances.data());
	for (const uint16_t a : E55RxSwitches()) E55Poke(u, a, E55Peek(0, a));
	for (int x = 0; x < 16; ++x) {
		const auto a = static_cast<uint16_t>(kSram55Part + kSram55PartSize * x + kPart55Fine);
		E55Poke(u, a, E55Peek(0, a));
	}
}

// Audio thread, start of a block: GUI switches to unit 0, lamps back to the GUI
void NukedSc55::E55PanelInput()
{
	if (instances.empty() || !E55HasUnit(instances[0])) return;
	uint32_t buttons = ui_panel_buttons.load(std::memory_order_relaxed);
	// ALL + MIDI CH changes the device ID, which has no GS parameter: unit 0 would then ignore
	// the host's GS messages and the other units not. Not given to the firmware, as on the SC-88.
	if (ui_panel_leds.load(std::memory_order_relaxed) & 1u) buttons &= ~kBtn55MidiCh;
	if (buttons != 0 || buttons != applied_buttons) {
		panel_active_until = render_frame_count + 1 +
		                     static_cast<uint64_t>(render_sample_rate_hz * kPanel55Seconds);
	}
#ifdef NUKED_SC55_ENGINE_88PRO
	// 88emu: the same switch matrix; its board decodes the lamps (bit 0 = ALL, bit 1 = MUTE)
	const auto ctx = instances[0].ctx;
	if (buttons != applied_buttons || buttons != 0) emu88_set_panel_buttons(ctx, buttons | panel_button_bits);
	applied_buttons = buttons;
	const uint32_t lamps = emu88_get_panel_leds(ctx);
	const bool all = (lamps & 1u) != 0, mute = (lamps & 2u) != 0;
#else
	auto& mcu = instances[0].emu->GetMCU();
	if (buttons != applied_buttons || buttons != 0) mcu.button_pressed = buttons | panel_button_bits;
	applied_buttons = buttons;
	// The firmware ORs the ALL / MUTE lamps into every panel column write (mk1: gate array
	// address, mk2: sub-CPU port 0). In ALL mode the MUTE lamp shows ALL + MUTE.
	const uint8_t port = mcu.is_mk1 ? mcu.io_sd : mcu.p0_data;
	const bool all = !(port & kLamp55All), mute = !(port & kLamp55Mute);
#endif
	if (all) all_mute55 = mute;
	ui_panel_leds.store((all ? 1u : 0u) | (mute ? 2u : 0u), std::memory_order_relaxed);
}

// Audio thread, start of a block: what unit 0's firmware changed during the last block (after
// panel input) goes to the other units and the state log; part MUTE flags to the other units.
void NukedSc55::E55PanelPump()
{
	if (instances.empty() || !E55HasUnit(instances[0])) return;
	const uint8_t* sram = E55Sram(0);
	if (!panel_seen_valid) {
		std::memcpy(panel_seen.data(), sram, panel_seen.size());
		panel_seen_valid = true;
	}
	const auto others = ~PolyRouter::Mask{1};
	const auto sysex = [&](uint8_t a1, uint8_t a2, const uint8_t* d, int n) { // GS DT1 40 a1 a2 d[0..n-1]
		uint8_t m[32] = {0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, a1, a2};
		int k = 8, sum = 0x40 + a1 + a2;
		for (int i = 0; i < n; ++i) sum += (m[k++] = d[i] & 0x7f);
		m[k++] = static_cast<uint8_t>((128 - sum % 128) % 128);
		m[k++] = 0xf7;
		const std::span<const uint8_t> msg{m, static_cast<size_t>(k)};
		state_log.AddSysEx(msg, 0);
		QueueMidi(router.RouteSysEx(msg, 0) & others, m, static_cast<size_t>(k), 0, 0);
	};
	const auto dt1 = [&](uint8_t a1, uint8_t a2, uint8_t v) { sysex(a1, a2, &v, 1); };
	const auto shrt = [&](uint8_t s, uint8_t d1, uint8_t d2, size_t len) {
		const uint8_t m[3] = {s, d1, d2};
		state_log.AddShort(m, 0);
		UiTrackShort(m, 0);
		QueueMidi(router.RouteShort(m, 0) & others, m, len, 0, 0);
	};
	const auto changed = [&](int off, int n) {
		return std::memcmp(sram + off, panel_seen.data() + off, static_cast<size_t>(n)) != 0;
	};
	if (render_frame_count < panel_active_until) {
		if (changed(kSys55Tune, 2)) {
			const int tune = sram[kSys55Tune] << 8 | sram[kSys55Tune + 1];
			const uint8_t d[4] = {static_cast<uint8_t>(tune >> 12 & 15), static_cast<uint8_t>(tune >> 8 & 15),
			                      static_cast<uint8_t>(tune >> 4 & 15), static_cast<uint8_t>(tune & 15)};
			sysex(0x00, 0x00, d, 4);
		}
		for (const auto& p : kSys55)
			if (sram[p.off] != panel_seen[p.off]) dt1(p.a1, p.a2, sram[p.off]);
		if (changed(kSys55Reserve, 16)) sysex(0x01, 0x10, sram + kSys55Reserve, 16);
		bool raw = false;
		for (int x = 0; x < 16; ++x) raw |= changed(kSram55Part + kSram55PartSize * x + kPart55Fine, 1);
		const auto rxs = E55RxSwitches();
		for (size_t k = 0; k <= rxs.size(); ++k) {
			if (k < rxs.size() ? sram[rxs[k]] == rx_seen55[k] : !raw) continue;
			for (int i = 1; i < NumInstances(); ++i)
				if (instances[i].awake) E55ApplyRxSwitches(instances[i]);
			break;
		}
		for (int x = 0; x < 16; ++x) {
			const int b = kSram55Part + kSram55PartSize * x;
			for (const auto& p : kPart55)
				if (sram[b + p[0]] != panel_seen[b + p[0]])
					dt1(static_cast<uint8_t>(0x10 | x), p[1], sram[b + p[0]]);
			for (const auto& p : kCtrl55)
				if (sram[b + p[0]] != panel_seen[b + p[0]])
					dt1(static_cast<uint8_t>(0x20 | x), p[1], sram[b + p[0]]);
			const uint8_t m = sram[b + kPart55Mode], was = panel_seen[b + kPart55Mode];
			if ((m ^ was) & 0x80) dt1(static_cast<uint8_t>(0x10 | x), 0x13, m >> 7);
			if ((m ^ was) & 0x03) dt1(static_cast<uint8_t>(0x10 | x), 0x14, m & 3);
			if ((m ^ was) & 0x60) dt1(static_cast<uint8_t>(0x10 | x), 0x15, m >> 5 & 3);
			for (int k = 0; k < 16; ++k) {
				const int off = k < 8 ? 0x0a : 0x0b;
				const uint8_t a2 = k < 8 ? kRx55A[k] : kRx55B[k - 8], bit = uint8_t(1u << (k & 7));
				if (a2 != 0 && ((sram[b + off] ^ panel_seen[b + off]) & bit))
					dt1(static_cast<uint8_t>(0x10 | x), a2, (sram[b + off] & bit) ? 1 : 0);
			}
			if (sram[b + kPart55Bank] != panel_seen[b + kPart55Bank] ||
			    sram[b + kPart55Prog] != panel_seen[b + kPart55Prog]) {
				const uint8_t ch = sram[b + 0x0c];
				if (ch < 16) {
					shrt(static_cast<uint8_t>(0xb0 | ch), 0, sram[b + kPart55Bank] & 0x7f, 3);
					shrt(static_cast<uint8_t>(0xc0 | ch), sram[b + kPart55Prog] & 0x7f, 0, 2);
				}
			}
		}
	}
	std::memcpy(panel_seen.data(), sram, panel_seen.size());
	{
		const auto rxs = E55RxSwitches();
		for (size_t k = 0; k < rxs.size() && k < rx_seen55.size(); ++k) rx_seen55[k] = sram[rxs[k]];
	}

	uint16_t rx = 0; // bit x set = GS block x not muted
	for (int x = 0; x < 16; ++x)
		if (sram[kSram55Part + kSram55PartSize * x + kPart55Flags] & kMute55Bit) rx |= uint16_t(1u << x);
	if (rx != applied_mute55) {
		for (int i = 1; i < NumInstances(); ++i)
			if (instances[i].awake) E55ApplyMutes(instances[i], rx);
		applied_mute55 = rx;
	}
}

void NukedSc55::E55ApplyMutes(Instance& inst, const uint16_t rx)
{
	if (!E55HasUnit(inst)) return;
	const int u = static_cast<int>(&inst - instances.data());
	for (int x = 0; x < 16; ++x) {
		const auto a = static_cast<uint16_t>(kSram55Part + kSram55PartSize * x + kPart55Flags);
		const uint8_t f = E55Peek(u, a);
		E55Poke(u, a, static_cast<uint8_t>((rx & (1u << x)) ? (f | kMute55Bit) : (f & ~kMute55Bit)));
	}
}

#ifdef NUKED_SC55_ENGINE_88PRO
int NukedSc55::UnitToneMap(const int i) const
{
	// tracked tone map of the unit (the panel LEDs do not show it reliably)
	return instances[i].ctx ? instances[i].applied_map : -1;
}
#endif

bool NukedSc55::GetLcd(const int unit, LcdSnapshot& out)
{
	std::unique_lock lock(units_mx, std::try_to_lock);
	if (!lock.owns_lock() || !lcd_ready.load() || unit < 0 || unit >= NumInstances()) return false;
#ifdef NUKED_SC55_ENGINE_88PRO
	int on = 0;
	if (!instances[unit].ctx ||
	    !emu88_get_display_memory(instances[unit].ctx, 0, out.dd, out.cg, &on))
		return false;
	out.on = on != 0;
	return true;
#else
	lcd_t& lcd = instances[unit].emu->GetLCD();
	std::lock_guard lk(lcd.mutex); // the MCU writes the LCD under this mutex
	// text as presented: rows settle per firmware refresh (issue #36, see lcd_t::LCD_Shown)
	std::memcpy(out.dd, lcd.LCD_Refreshes ? lcd.LCD_Shown : lcd.LCD_Data, sizeof(out.dd));
	std::memcpy(out.cg, lcd.LCD_CG, sizeof(out.cg));
	out.on = lcd.enable.load();
	return true;
#endif
}

NukedSc55::InstanceDiag NukedSc55::Diag(const int i) const
{
	const auto& in = instances[i];
	return {in.awake, router.MeasuredLoad(i), in.silent_frames, router.OwnsNotes(i),
	        in.last_peak, in.last_wake_ms, in.last_wake_bytes};
}

int NukedSc55::ActivePartials(const int i) const
{
#ifdef NUKED_SC55_ENGINE_88PRO
	// Voices whose effective amplitude (amp envelope x TVA gain) is non-zero
	const auto ctx = instances[i].ctx;
	return ctx ? std::max(0, emu88_get_active_voice_count(ctx)) : 0;
#endif
	// A partial counts as sounding while its TVA envelope level
	// (PCM RAM2 word 10) is non-zero. The firmware keeps all voice slots
	// enabled permanently, so the voice-enable mask can't be used.
	const auto& pcm = instances[i].emu->GetPCM();
	const uint32_t enabled = pcm.voice_mask & pcm.voice_mask_pending;
	int n = 0;
	for (int s = 0; s < 28; ++s) {
		if (((enabled >> s) & 1) && pcm.ram2[s][10] != 0) {
			++n;
		}
	}
	return n;
}

// Partials that count as load. After an abrupt stop (All Sound Off) the SC-55
// firmware can leave partials parked at a tiny non-zero TVA level that never
// decays; an instance that has been silent for the whole sleep period has no
// audible voice left, so those must not block sleeping or steer routing.
int NukedSc55::SoundingPartials(const int i) const
{
	const auto& inst = instances[i];
	if (!inst.awake || inst.silent_frames >= sleep_after_frames) return 0;
	return ActivePartials(i);
}

void NukedSc55::MeasureLoad()
{
	for (int i = 0; i < NumInstances(); ++i) {
		router.SetMeasuredLoad(i, SoundingPartials(i));
	}
}

void NukedSc55::RenderInstance(Instance& inst, const uint32_t num_frames)
{
	if (!inst.awake) {
		return;
	}
	const auto available = [&] {
		return static_cast<uint32_t>(inst.buf_l.size() - inst.read_pos);
	};
#ifdef NUKED_SC55_ENGINE_88PRO
	for (const auto& ev : inst.queue) {
		if (available() < ev.frame) E88RenderFrames(inst, ev.frame - available());
		emu88_parse_stream_on_port(inst.ctx, ev.port, midi_bytes.data() + ev.offset, ev.size);
	}
	inst.queue.clear();
	if (available() < num_frames) E88RenderFrames(inst, num_frames - available());
	return;
#endif
	for (const auto& ev : inst.queue) {
		while (available() < ev.frame) {
			StepUnit(inst);
		}
		PostToUnit(inst, std::span{midi_bytes.data() + ev.offset, ev.size});
	}
	inst.queue.clear();

	while (available() < num_frames) {
		StepUnit(inst);
	}
}

// The SC-55 core's MIDI receive buffer is a ring of uart_buffer_size bytes that MCU_PostUART
// overwrites without a check: more than 8 KiB at once (a large SysEx block from the host, or a
// long replay when a unit wakes up) used to lose everything before the last 8 KiB silently.
// Bytes that do not fit now wait here and are handed on as the firmware takes bytes in, like
// MIDI arriving over the cable. With room to spare (the normal case) nothing changes.
static size_t UartFree(const mcu_t& mcu)
{
	const uint32_t used = (mcu.uart_write_ptr + uart_buffer_size - mcu.uart_read_ptr) % uart_buffer_size;
	return uart_buffer_size - 1 - used;
}

void NukedSc55::PostToUnit(Instance& inst, std::span<const uint8_t> data)
{
	if (inst.uart_wait.empty()) {
		const size_t n = std::min(UartFree(inst.emu->GetMCU()), data.size());
		inst.emu->PostMIDI(data.first(n));
		data = data.subspan(n);
		if (data.empty()) return;
		inst.uart_wait_pos = 0;
	}
	inst.uart_wait.insert(inst.uart_wait.end(), data.begin(), data.end());
}

void NukedSc55::FeedUart(Instance& inst)
{
	const size_t n = std::min(UartFree(inst.emu->GetMCU()), inst.uart_wait.size() - inst.uart_wait_pos);
	if (n == 0) return;
	inst.emu->PostMIDI(std::span{inst.uart_wait.data() + inst.uart_wait_pos, n});
	inst.uart_wait_pos += n;
	if (inst.uart_wait_pos == inst.uart_wait.size()) {
		inst.uart_wait.clear();
		inst.uart_wait_pos = 0;
	}
}

void NukedSc55::StepUnit(Instance& inst)
{
	MCU_Step(inst.emu->GetMCU());
	if (!inst.uart_wait.empty()) FeedUart(inst);
}

// Steps until the MIDI input is consumed. A unit whose firmware stopped reading the UART must not
// hold the audio thread forever: after a generous budget (far above any legitimate backlog, which
// is about 13 million steps for 10 KB) the rest is dropped.
void NukedSc55::DrainUnit(Instance& inst)
{
	constexpr uint64_t max_steps = 100'000'000;
	for (uint64_t n = 0; !UnitDrained(inst); ++n) {
		if (n >= max_steps) {
			auto& mcu = inst.emu->GetMCU();
			std::fprintf(stderr, "NukedSc55: MIDI input not consumed (%zu waiting, ring %u..%u), dropped\n",
			             inst.uart_wait.size() - inst.uart_wait_pos, unsigned(mcu.uart_read_ptr), unsigned(mcu.uart_write_ptr));
			inst.uart_wait.clear();
			inst.uart_wait_pos = 0;
			mcu.uart_read_ptr = mcu.uart_write_ptr;
			return;
		}
		StepUnit(inst);
	}
}

bool NukedSc55::UnitDrained(const Instance& inst)
{
	const auto& mcu = inst.emu->GetMCU();
	return mcu.uart_read_ptr == mcu.uart_write_ptr && inst.uart_wait.empty();
}

void NukedSc55::RenderAudio(const uint32_t num_frames)
{
	log("RenderAudio: num_frames: %d", num_frames);

	DispFeed();
	// Only awake instances; a single one is rendered inline (no thread
	// hand-off), which keeps low-polyphony CPU use at the original level.
	awake_list.clear();
	for (int i = 0; i < NumInstances(); ++i) {
		if (instances[i].awake) awake_list.push_back(i);
	}
	const int n_awake = static_cast<int>(awake_list.size());
	if (n_awake == 1) {
		RenderInstance(instances[awake_list[0]], num_frames);
	} else {
		pool.Run(n_awake, [&](int k) {
			RenderInstance(instances[awake_list[k]], num_frames);
		});
	}

	// Silence detection (for putting idle instances to sleep). Measured as
	// the peak-to-peak span since the silent run began, so any constant
	// output offset (unit 0 keeps its idle DC, and the idle level after
	// playing can differ from the one measured at boot) can't hide silence.
	for (auto& inst : instances) {
		if (!inst.awake || num_frames == 0) continue; // (an empty block has no sample to look at)
		float lo_l = inst.buf_l[inst.read_pos], hi_l = lo_l;
		float lo_r = inst.buf_r[inst.read_pos], hi_r = lo_r;
		float peak = 0.0f;
		for (uint32_t f = 0; f < num_frames; ++f) {
			const float l = inst.buf_l[inst.read_pos + f];
			const float r = inst.buf_r[inst.read_pos + f];
			lo_l = std::min(lo_l, l); hi_l = std::max(hi_l, l);
			lo_r = std::min(lo_r, r); hi_r = std::max(hi_r, r);
			peak = std::max(peak, std::max(std::abs(l - inst.dc_l), std::abs(r - inst.dc_r)));
		}
		inst.last_peak = peak;
		if (inst.silent_frames == 0) {
			inst.sil_lo_l = lo_l; inst.sil_hi_l = hi_l;
			inst.sil_lo_r = lo_r; inst.sil_hi_r = hi_r;
		} else {
			inst.sil_lo_l = std::min(inst.sil_lo_l, lo_l); inst.sil_hi_l = std::max(inst.sil_hi_l, hi_l);
			inst.sil_lo_r = std::min(inst.sil_lo_r, lo_r); inst.sil_hi_r = std::max(inst.sil_hi_r, hi_r);
		}
		// "Silent": span below four output LSBs of the SC-55 (~-66 dBFS
		// peak-to-peak); the mk1 output keeps toggling by one LSB even
		// without any sounding voice.
		const bool quiet = inst.sil_hi_l - inst.sil_lo_l < 5e-4f &&
		                   inst.sil_hi_r - inst.sil_lo_r < 5e-4f;
		if (quiet) {
			inst.silent_frames += num_frames;
		} else {
			// restart the run with this block alone
			inst.silent_frames = (hi_l - lo_l < 5e-4f && hi_r - lo_r < 5e-4f) ? num_frames : 0;
			inst.sil_lo_l = lo_l; inst.sil_hi_l = hi_l;
			inst.sil_lo_r = lo_r; inst.sil_hi_r = hi_r;
		}
	}

	// Mix: sum all awake instances (each a complete SC-55 incl. effects)
	for (uint32_t f = 0; f < num_frames; ++f) {
		float l = 0.0f, r = 0.0f;
		for (auto& inst : instances) {
			if (!inst.awake) continue;
			l += inst.buf_l[inst.read_pos + f] - inst.dc_l;
			r += inst.buf_r[inst.read_pos + f] - inst.dc_r;
		}
		PublishFrame(l, r);
	}

	for (auto& inst : instances) {
		if (!inst.awake) continue;
		inst.read_pos += num_frames;
		// Keep only the few overshoot frames of the last MCU step
		if (inst.read_pos > 4096) {
			inst.buf_l.erase(inst.buf_l.begin(),
			                 inst.buf_l.begin() + inst.read_pos);
			inst.buf_r.erase(inst.buf_r.begin(),
			                 inst.buf_r.begin() + inst.read_pos);
			inst.read_pos = 0;
		}
	}
}

//----------------------------------------------------------------------------
// UI data, commands and settings
//----------------------------------------------------------------------------
void NukedSc55::UiResetParts()
{
	for (auto& p : ui_parts) {
		p.prog = 0; p.bank = 0; p.vol = 100; p.pan = 64;
		p.rev = 40; p.cho = 0; p.expr = 127; p.key_shift = 0x40;
	}
#ifdef NUKED_SC55_ENGINE_88PRO
	if (Is8850())
		for (auto& inst : instances) // a reset returns the parts to the SC-8850 map (sleeping units: with the replay)
			if (inst.awake) inst.applied_map = 3;
#endif
}

void NukedSc55::UiTrackShort(const uint8_t* d, const int port)
{
	const int ch = d[0] & 0x0f;
	auto& p      = ui_parts[(port % NumPorts()) * 16 + ch];
	switch (d[0] & 0xf0) {
	case 0x90:
		if (d[2] != 0) {
			// SC-55 style level bar: velocity scaled by volume and expression
			const int lvl = d[2] * p.vol.load() * p.expr.load() / (127 * 127);
			uint8_t cur   = p.hit.load(std::memory_order_relaxed);
			while (lvl > cur && !p.hit.compare_exchange_weak(cur, uint8_t(lvl))) {}
		}
		break;
	case 0xb0:
		switch (d[1]) {
		case 0: p.bank = d[2]; break;
		case 7: p.vol = d[2]; break;
		case 10: p.pan = d[2]; break;
		case 11: p.expr = d[2]; break;
		case 91: p.rev = d[2]; break;
		case 93: p.cho = d[2]; break;
		case 121: p.expr = 127; break;
		}
		break;
	case 0xc0: p.prog = d[1] & 0x7f; break;
	}
}

#ifdef NUKED_SC55_ENGINE_88PRO
// SC-88 Pro front-panel switches (88emu Sc88ProButton bits)
namespace {
constexpr uint32_t Btn88Map  = 1u << 1; // Sc88ProButton::Sc88Map
constexpr uint32_t Btn55Map  = 1u << 2; // Sc88ProButton::Sc55Map
constexpr uint32_t BtnAll    = 1u << 6; // Sc88ProButton::InstAll
}
#endif

// Falcosoft's "GS MT-32 Mode" (GS_MT32_Mode.syx, 27 DT1 messages): a GS Reset, then the MT-32 / CM-64 tones (bank 127 / 126, drum set 128) and the pitch bend
// range of every part. Used by the SETUP menu entry "MT-32" (a one-time reset like GM / GS).
static const uint8_t kMt32Mode[] = {
	0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x00, 0x7f, 0x00, 0x41, 0xf7,
	0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x10, 0x00, 0x00, 0x7f, 0x31, 0xf7,
	0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x11, 0x00, 0x7f, 0x00, 0x30, 0xf7,
	0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x12, 0x00, 0x7f, 0x44, 0x6b, 0xf7,
	0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x13, 0x00, 0x7f, 0x30, 0x7e, 0xf7,
	0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x14, 0x00, 0x7f, 0x5f, 0x4e, 0xf7,
	0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x15, 0x00, 0x7f, 0x4e, 0x5e, 0xf7,
	0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x16, 0x00, 0x7f, 0x29, 0x02, 0xf7,
	0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x17, 0x00, 0x7f, 0x03, 0x27, 0xf7,
	0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x18, 0x00, 0x7f, 0x6e, 0x3b, 0xf7,
	0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x19, 0x00, 0x7f, 0x7a, 0x2e, 0xf7,
	0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x1a, 0x00, 0x7e, 0x00, 0x28, 0xf7,
	0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x1b, 0x00, 0x7e, 0x00, 0x27, 0xf7,
	0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x1c, 0x00, 0x7e, 0x00, 0x26, 0xf7,
	0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x1d, 0x00, 0x7e, 0x00, 0x25, 0xf7,
	0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x1e, 0x00, 0x7e, 0x00, 0x24, 0xf7,
	0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x1f, 0x00, 0x7e, 0x00, 0x23, 0xf7,
	0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x20, 0x10, 0x4c, 0x44, 0xf7,
	0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x21, 0x10, 0x4c, 0x43, 0xf7,
	0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x22, 0x10, 0x4c, 0x42, 0xf7,
	0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x23, 0x10, 0x4c, 0x41, 0xf7,
	0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x24, 0x10, 0x4c, 0x40, 0xf7,
	0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x25, 0x10, 0x4c, 0x3f, 0xf7,
	0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x26, 0x10, 0x4c, 0x3e, 0xf7,
	0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x27, 0x10, 0x4c, 0x3d, 0xf7,
	0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x28, 0x10, 0x4c, 0x3c, 0xf7,
	0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x29, 0x10, 0x4c, 0x3b, 0xf7,
};

// The GS Reset goes out at once, the rest 0.1 s later (as long as the firmware needs for a reset), then
// one message every 2 ms. Each message is logged like one from the host, so units that wake later get
// the same tones, and the host's MIDI waits until the last one is through.
void NukedSc55::SendMt32Mode()
{
	const int ports = state_log.DoubleModule() ? 2 : 1;
	const uint64_t gap   = std::max<uint64_t>(1, static_cast<uint64_t>(render_sample_rate_hz * 0.002));
	const uint64_t start = render_frame_count + static_cast<uint64_t>(render_sample_rate_hz * 0.1);
	constexpr uint64_t kUnplaced = ~uint64_t{0};
	for (uint8_t port = 0; port < ports; ++port) {
		uint64_t frame = start;
		for (size_t i = 0; i < sizeof(kMt32Mode);) {
			size_t end = i;
			while (kMt32Mode[end] != 0xf7) ++end;
			++end;
			const bool reset = (i == 0);
			script_steps.push_back({reset ? render_frame_count : frame, port, {kMt32Mode + i, kMt32Mode + end}});
			if (!reset) frame += gap;
#ifdef NUKED_SC55_ENGINE_88PRO
			// 88emu devices: the part's tone again with Bank LSB 1 (SC-55 map). The SC-88 boots with its
			// own map, which has no bank 127 / 126 (silent without this); on the others the LCD then
			// shows the MT-32 names (Issue #47), the sound stays the same.
			if (const uint8_t* m = kMt32Mode + i; end - i == 12 && m[5] == 0x40 && (m[6] & 0xf0) == 0x10 && m[7] == 0x00) {
				const int x = m[6] & 0x0f;
				const auto ch = static_cast<uint8_t>(x == 0 ? 9 : (x <= 9 ? x - 1 : x));
				script_steps.push_back({kUnplaced, port, {uint8_t(0xb0 | ch), 0x00, m[8]}});
				script_steps.push_back({kUnplaced, port, {uint8_t(0xb0 | ch), 0x20, 0x01}});
				script_steps.push_back({kUnplaced, port, {uint8_t(0xc0 | ch), m[9]}});
			}
#endif
			i = end;
		}
		// the tone messages go after the last SysEx (frames assigned in sending order)
		for (auto& s : script_steps)
			if (s.port == port && s.frame == kUnplaced) { s.frame = frame; frame += gap; }
		std::stable_sort(script_steps.begin(), script_steps.end(),
		                 [](const ScriptStep& a, const ScriptStep& b) { return a.frame < b.frame; });
		hold_until = std::max(hold_until, script_steps.back().frame + gap * 4);
	}
}

// Audio thread, start of a block: the scripted messages that are due
void NukedSc55::ReleaseScriptSteps()
{
	size_t done = 0;
	for (; done < script_steps.size() && script_steps[done].frame <= render_frame_count; ++done) {
		const auto& s = script_steps[done];
		if (s.bytes[0] != 0xf0) { // channel message (bank select, program change)
			state_log.AddShort(s.bytes.data(), s.port);
			UiTrackShort(s.bytes.data(), s.port);
			QueueMidi(router.RouteShort(s.bytes.data(), s.port), s.bytes.data(), s.bytes.size(), 0, s.port);
			continue;
		}
		const std::span<const uint8_t> msg{s.bytes};
		state_log.AddSysEx(msg, s.port);
		if (StateLog::IsReset(msg, XgOnResets())) {
			UiResetParts();
#ifdef NUKED_SC55_ENGINE_88PRO
			if (Is8850()) DotShow(false);
#endif
		}
		QueueMidi(router.RouteSysEx(msg, s.port), msg.data(), msg.size(), 0, s.port);
	}
	script_steps.erase(script_steps.begin(), script_steps.begin() + static_cast<std::ptrdiff_t>(done));
}

void NukedSc55::HandleUiCommands()
{
	const int cmd = ui_command.exchange(0);
	if (cmd == 10) SendMt32Mode();
	ReleaseScriptSteps();
	// Release a panel button pressed in an earlier block (SC-55 units)
	if (panel_button_blocks > 0 && --panel_button_blocks == 0 && !instances.empty()) {
#ifndef NUKED_SC55_ENGINE_88PRO
		instances[0].emu->GetMCU().button_pressed = 0;
#endif
		panel_button_bits = 0;
	}
	if ((cmd == 3 || cmd == 4) && NumPorts() <= 2) { // front-panel PART < / PART > on unit 0 (SC-8850: own panel)
		const uint32_t bit = (cmd == 3) ? (1u << 22) : (1u << 14);
#ifdef NUKED_SC55_ENGINE_88PRO
		auto& inst = instances[0];
		if (inst.ctx && inst.seq_len == 0) {
			inst.seq_mask[0] = bit;
			inst.seq_len     = 2; // press + release, keeps the tone map
			inst.seq_pos     = 0;
			inst.seq_map     = inst.applied_map;
			inst.seq_left    = static_cast<uint32_t>(emu88_get_device_samplerate(inst.ctx) * 0.15);
			emu88_set_panel_buttons(inst.ctx, bit);
		}
#else
		instances[0].emu->GetMCU().button_pressed = bit;
		panel_button_bits   = bit;
		panel_button_blocks = 12; // ~0.1 s at typical block sizes
#endif
		return;
	}
#ifdef NUKED_SC55_ENGINE_88PRO
	if (cmd == 5 && HasToneMap()) { // front-panel ALL on unit 0 (SC-88 Pro): latching ALL view
		auto& inst = instances[0];
		if (inst.ctx && inst.seq_len == 0) {
			inst.seq_mask[0] = BtnAll;
			inst.seq_len     = 2; // press + release, keeps the tone map
			inst.seq_pos     = 0;
			inst.seq_map     = inst.applied_map;
			inst.seq_left    = static_cast<uint32_t>(emu88_get_device_samplerate(inst.ctx) * 0.15);
			emu88_set_panel_buttons(inst.ctx, BtnAll);
		}
		return;
	}
#endif
#ifdef NUKED_SC55_ENGINE_88PRO
	if (IsLa() && (cmd == 1 || cmd == 11)) {
		// MT-32 / CM-32L: "All notes off" (the firmware ignores All Sound Off: notes released, hold
		// pedal off, the queued MIDI dropped) and "Send Reset" (All parameters reset, as the
		// firmware's own power-on initialization)
		for (auto& inst : instances)
			if (inst.ctx) (cmd == 1) ? emu88_play_silence(inst.ctx) : emu88_play_device_reset(inst.ctx);
		if (cmd == 11) {
			UiResetParts();
			hold_until = render_frame_count + static_cast<uint64_t>(render_sample_rate_hz * 0.3);
		}
		return;
	}
#endif
	if (cmd == 1) { // all sound off + all notes off + reset controllers
		for (uint8_t port = 0; port < NumPorts(); ++port) {
			for (uint8_t ch = 0; ch < 16; ++ch) {
				for (uint8_t cc : {120, 123}) {
					const uint8_t m[3] = {uint8_t(0xb0 | ch), cc, 0};
					state_log.AddShort(m, port);
					QueueMidi(router.RouteShort(m, port), m, 3, 0, port);
				}
			}
		}
	} else if (cmd == 2 || cmd == 6 || (cmd == 7 && HasGm2()) || (cmd == 12 && HasXgReset()) ||
	           ((cmd == 8 || cmd == 9) && HasSystemMode())) {
		// SETUP menu "Send Reset" (GM / GS / XG / GM2) and "System Mode" (Mode 1 / Mode 2)
		static const uint8_t gm[]  = {0xf0, 0x7e, 0x7f, 0x09, 0x01, 0xf7};
		static const uint8_t gs[]  = {0xf0, 0x41, 0x10, 0x42, 0x12, 0x40,
		                              0x00, 0x7f, 0x00, 0x41, 0xf7};
		static const uint8_t gm2[] = {0xf0, 0x7e, 0x7f, 0x09, 0x03, 0xf7};
		// the XG System On of Yamaha: the SC-88 Pro firmware answers with its (unofficial) XG fallback mode
		static const uint8_t xgon[] = {0xf0, 0x43, 0x10, 0x4c, 0x00, 0x00, 0x7e, 0x00, 0xf7};
		static const uint8_t md1[] = {0xf0, 0x41, 0x10, 0x42, 0x12, 0x00,
		                              0x00, 0x7f, 0x00, 0x01, 0xf7};
		static const uint8_t md2[] = {0xf0, 0x41, 0x10, 0x42, 0x12, 0x00,
		                              0x00, 0x7f, 0x01, 0x00, 0xf7};
		std::span<const uint8_t> msg;
		switch (cmd) {
		case 6: msg = gm; break;
		case 7: msg = gm2; break;
		case 8: msg = md1; system_mode = 0; break;
		case 9: msg = md2; system_mode = 1; break;
		case 12: // SC-88 Pro: the real XG System On, the firmware does the rest
#ifdef NUKED_SC55_ENGINE_88PRO
			if (Is88Pro()) { msg = xgon; break; }
#endif
			msg = gs;
			break;
		default: msg = gs; break; // GS, and XG (a GS Reset, then XG mode: GM2 would switch the SC-8820 to its GM2 sound map)
		}
		if (cmd == 12 && HasXg()) xg.Enable();
		else xg.Disable();
		// Mode 2 (Double Module): GM On / GS Reset reach only the part group of the MIDI IN
		// they arrive on, so the menu sends them on IN A and IN B to reset the whole module
		const int ports = (cmd != 8 && cmd != 9 && state_log.DoubleModule()) ? 2 : 1;
		for (uint8_t port = 0; port < ports; ++port) {
			state_log.AddSysEx(msg, port);
			QueueMidi(router.RouteSysEx(msg, port), msg.data(), msg.size(), 0, port);
		}
#ifdef NUKED_SC55_ENGINE_88PRO
		if (Is8820()) TrackGsGm(msg);
#endif
		UiResetParts();
#ifdef NUKED_SC55_ENGINE_88PRO
		if (Is8850()) DotShow(false);
#endif
		// The next host events wait until the firmware has finished the reset (measured with
		// tools/test/reset26: notes are exact from 50-100 ms after GM/GS/GM2, from 150 ms
		// after a System Mode Set on the SC-88 Pro)
		const double hold = (cmd == 8 || cmd == 9) ? 0.2 : 0.1;
		hold_until = render_frame_count + static_cast<uint64_t>(render_sample_rate_hz * hold);
	}
}

#ifdef NUKED_SC55_ENGINE_88PRO
// Settle time after a replayed reset: a System Mode Set (00 00 7F) keeps the firmware
// busy for about 150 ms (tools/test/reset26), GM / GS / GM2 for less than 60 ms
double NukedSc55::ResetSettleSeconds(const StateLog::Entry& e)
{
	const auto& m = e.bytes;
	return (m.size() >= 10 && m[1] == 0x41 && m[5] == 0x00 && m[6] == 0x00 && m[7] == 0x7f) ? 0.2 : 0.06;
}
#endif

bool NukedSc55::HasXgReset() const
{
#ifdef NUKED_SC55_ENGINE_88PRO
	return Is8820() || Is88Pro();
#else
	return false;
#endif
}

bool NukedSc55::HasXg() const
{
#ifdef NUKED_SC55_ENGINE_88PRO
	return Is8820();
#else
	return false;
#endif
}

// Audio thread: one message of the XG translation, handled like one from the host
void NukedSc55::EmitXg(const XgTranslate::Msg& m, const uint8_t port, const uint32_t render_frame)
{
	if (m.b[0] == 0xf0) {
		const std::span<const uint8_t> msg{m.b.data(), m.n};
#ifdef NUKED_SC55_ENGINE_88PRO
		if (Is8820()) TrackGsGm(msg);
#endif
		state_log.AddSysEx(msg, port);
		QueueMidi(router.RouteSysEx(msg, port), msg.data(), msg.size(), render_frame, port);
	} else {
		state_log.AddShort(m.b.data(), port);
		UiTrackShort(m.b.data(), port);
		QueueMidi(router.RouteShort(m.b.data(), port), m.b.data(), m.n, render_frame, port);
	}
}

bool NukedSc55::HasGm2() const
{
#ifdef NUKED_SC55_ENGINE_88PRO
	return model == Model::Sc8850 || model == Model::Sc8820; // both carry the GM2 logo
#else
	return false;
#endif
}

bool NukedSc55::HasSystemMode() const
{
#ifdef NUKED_SC55_ENGINE_88PRO
	return model == Model::Sc88 || model == Model::Sc88Pro;
#else
	return false;
#endif
}

const char* NukedSc55::ModelName() const
{
	switch (model) {
	case Model::Sc55_v1_00: return "SC-55 v1.00";
	case Model::Sc55_v1_10: return "SC-55 v1.10";
	case Model::Sc55_v1_20: return "SC-55 v1.20";
	case Model::Sc55_v1_21: return "SC-55 v1.21";
	case Model::Sc55_v2_00: return "SC-55 v2.00";
#ifdef NUKED_SC55_ENGINE_88PRO
	case Model::Sc88Pro: return "SC-88 Pro";
	case Model::Sc8850: return "SC-8850";
	case Model::Sc88: return "SC-88";
	case Model::Sc8820: return "SC-8820";
	case Model::Mt32: return "MT-32 / CM-32L";
	case Model::Sc55E: return IsMk2() ? "SC-55mk2 (88emu)" : "SC-55 v1.21 (88emu)";
#endif
	default: return "SC-55mk2 v1.01";
	}
}

// The limit lives only in the plugin state (CLAP state / VST2 chunk), which
// the host stores with its project; the plugin itself writes no files.
void NukedSc55::SetMaxVoices(const int v)
{
	max_voices = std::clamp(v, 1, std::max(1, MaxSelectableVoices()));
}

void NukedSc55::NotifyStateChanged()
{
	if (state_changed_callback) {
		state_changed_callback(); // VST2 bridge
		return;
	}
	if (host && host->get_extension) {
		const auto st = static_cast<const clap_host_state_t*>(
		        host->get_extension(host, CLAP_EXT_STATE));
		if (st && st->mark_dirty) st->mark_dirty(host);
	}
}

// GAIN knob: -12 .. +12 dB plus the level matching of the model (SC-55: none, so 0 dB = 1.0)
#ifdef NUKED_SC55_ENGINE_88PRO
float NukedSc55::GainFactor(const float gain_db) const
{
	return std::pow(10.0f, (std::clamp(gain_db, kGainMinDb, kGainMaxDb) + LevelMatchDb()) / 20.0f);
}
#else
float NukedSc55::GainFactor(const float gain_db)
{
	return std::pow(10.0f, (std::clamp(gain_db, kGainMinDb, kGainMaxDb) + kLevelMatchDb) / 20.0f);
}
#endif

#ifdef NUKED_SC55_ENGINE_88PRO
// SC-55 on 88emu: hand the ROM set to 88emu and find out which board it is for. Embedded (locations 0..4 =
// on-chip ROM, program ROM, wave ROMs 1..3 as dumped; a 512 KiB program ROM is the mkII's) or from the
// ROM folders (SC-55 v1.21 first, then the mkII).
bool NukedSc55::E55SetRoms()
{
#ifdef NUKED_SC55_EMBED_ROMS
	const uint8_t* rp[5] = {};
	size_t rn[5]         = {};
	EmbeddedImages(rp, rn);
	e55_mk2 = rn[1] == 0x80000;
	if (emu88_set_sc55_rom_images(e55_mk2 ? EMU88_DEVICE_SC55MK2 : EMU88_DEVICE_SC55, rp[0], rn[0], rp[1], rn[1],
	                              rp[2], rn[2], rp[3], rn[3], rp[4], rn[4]) != EMU88_RC_OK) {
		log("88emu: embedded SC-55 ROM set invalid");
		return false;
	}
	return true;
#else
#ifndef NUKED_SC55_MULTI // (multi plug-in: all ROM folders were added in ScanEntries())
	for (const auto& base : GetRomBasePaths()) {
		emu88_add_rom_path((base / "SC-55-v1.21").string().c_str());
		emu88_add_rom_path((base / "SC-55mk2-v1.01").string().c_str());
		emu88_add_rom_path(base.string().c_str());
	}
#endif
	if (emu88_is_device_available(EMU88_DEVICE_SC55)) e55_mk2 = false;
	else if (emu88_is_device_available(EMU88_DEVICE_SC55MK2)) e55_mk2 = true;
	else {
		log("88emu: no SC-55 ROM set found");
		return false;
	}
	return true;
#endif
}
#endif

#ifdef NUKED_SC55_ENGINE_88PRO

float NukedSc55::GainFromLegacyVolume(const int vol) const
{
	// The old VOLUME knob: 0 = off, else -60 dB .. 0 dB without level matching
	if (vol <= 0) return kGainMinDb;
	const float old_db = (std::min(vol, 1000) / 1000.0f - 1.0f) * 60.0f;
	return std::clamp(old_db - LevelMatchDb(), kGainMinDb, kGainMaxDb);
}

// Boot one SC-88 Pro unit: create the device, set the selected tone map on its panel,
// measure its idle DC offset. Called for unit 0 in Activate(), for the others possibly
// from background threads (they only touch their own Instance).
bool NukedSc55::E88BootUnit(const int i)
{
		auto& inst = instances[i];
		if (inst.ctx) {
			emu88_free_context(inst.ctx);
			inst.ctx = nullptr;
		}
		inst.ctx = emu88_create_context();
		switch (D()) {
		case Dev::Sc8850: emu88_select_device(inst.ctx, EMU88_DEVICE_SC8850); break;
		case Dev::Sc8820: emu88_select_device(inst.ctx, EMU88_DEVICE_SC8820); break;
		case Dev::Sc88: emu88_select_device(inst.ctx, EMU88_DEVICE_SC88); break;
		case Dev::La: emu88_select_device(inst.ctx, kLaDeviceIds[std::clamp(la_active.load(), 0, kLaDevices - 1)]); break;
		case Dev::Sc55E: emu88_select_device(inst.ctx, e55_mk2 ? EMU88_DEVICE_SC55MK2 : EMU88_DEVICE_SC55); break;
		case Dev::Sc88Pro: emu88_select_device(inst.ctx, EMU88_DEVICE_SC88PRO); break;
		}
		emu88_set_stereo_output_samplerate(inst.ctx, 0); // device rate (32 kHz)
		if (IsLa()) emu88_set_fast_boot_seconds(inst.ctx, kLaBootSeconds);
		if (emu88_open_synth(inst.ctx) != EMU88_RC_OK) {
			log("%s: open_synth failed (ROMs?)", ModelName());
			emu88_free_context(inst.ctx);
			inst.ctx = nullptr;
			return false;
		}
		inst.buf_l.clear();
		inst.buf_r.clear();
		inst.read_pos = 0;
		inst.queue.clear();
		inst.queue.reserve(1024);
		inst.buf_l.reserve(1 << 16);
		inst.buf_r.reserve(1 << 16);
		inst.seq_len     = 0;
		// no tone maps (MT-32, SC-55), else it boots with its own map (SC-8820 / SC-8850, SC-88, SC-88 Pro)
		inst.applied_map = DefaultToneMap();
		E88ApplyMapSync(inst, tone_map.load());
		if (Is8850() && i == 0) E88SyncBoot(inst); // what unit 0's panel can change, as booted
		if (Is55E()) {
			// As the Nuked SC-55 plug-ins: a GS Reset after the boot (the units start in GS mode alike)
			emu88_play_device_reset(inst.ctx);
			E88RenderFrames(inst, static_cast<size_t>(emu88_get_device_samplerate(inst.ctx) * 0.1));
			inst.buf_l.clear();
			inst.buf_r.clear();
			if (i == 0) { // unit 0's panel: parameter memory as booted
				panel_seen_valid = false;
				applied_buttons  = 0;
				applied_mute55   = 0xffff;
			}
		}
		if ((Is88() || Is88Pro()) && i == 0) { // panel edits are read from the end of the log as booted
			edit_cursor     = -1;
			applied_buttons = gui_buttons = 0;
			all_eq_on       = true;
		}
		E88RenderFrames(inst, 2048);
		double sl = 0.0, sr = 0.0;
		for (size_t f = 1024; f < 2048; ++f) {
			sl += inst.buf_l[f];
			sr += inst.buf_r[f];
		}
		inst.dc_l = (i == 0) ? 0.0f : static_cast<float>(sl / 1024.0);
		inst.dc_r = (i == 0) ? 0.0f : static_cast<float>(sr / 1024.0);
		inst.buf_l.clear();
		inst.buf_r.clear();
	return inst.ctx != nullptr;
}

void NukedSc55::JoinBootThreads()
{
	for (auto& t : boot_threads)
		if (t.joinable()) t.join();
	boot_threads.clear();
}

// A short MIDI message from the panel (PREVIEW, MUTE), routed like host input.
void NukedSc55::InjectShort(const uint8_t s, const uint8_t d1, const uint8_t d2, const uint16_t port)
{
	clap_event_midi_t ev{};
	ev.port_index      = port; // 1 = IN B (same as the second CLAP note port)
	ev.header.size     = sizeof(ev);
	ev.header.time     = 0;
	ev.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
	ev.header.type     = CLAP_EVENT_MIDI;
	ev.data[0] = s; ev.data[1] = d1; ev.data[2] = d2;
	injecting = true;
	ProcessEvent(&ev.header, 0);
	injecting = false;
}

//----------------------------------------------------------------------------
// SC-88 Pro unit helpers (88emu)
//----------------------------------------------------------------------------

// Tone-map switching like on the hardware front panel. Both map buttons
// toggle: SC-55 MAP switches SC-55 <-> SC-88 Pro (from SC-88: to SC-55),
// SC-88 MAP switches SC-88 <-> SC-88 Pro (from SC-55: to SC-88). The panel
// LEDs do not reliably show the map, so the state of every unit is tracked
// (boot = SC-88 Pro); nothing else presses these buttons and GS resets keep
// the map. ALL (latching, LED 0) makes the press apply to all parts.
// SC-88: its only map key INST MAP (same switch bit as SC-55 MAP) toggles SC-55 <-> SC-88.
static uint32_t E88MapKey(const bool sc88, const int from, const int to)
{
	if (sc88) return Btn55Map;
	if (to == 0) return Btn55Map;
	if (to == 1) return Btn88Map;
	return from == 0 ? Btn55Map : Btn88Map; // back to SC-88 Pro
}

// Render frames into the unit's buffer; advances a pending panel sequence
// (each button: press 0.15 s, release 0.35 s).
void NukedSc55::E88RenderFrames(Instance& inst, size_t frames)
{
	float tmp[2 * 256];
	while (frames > 0) {
		uint32_t n = static_cast<uint32_t>(std::min<size_t>(frames, 256));
		if (inst.seq_len > 0) n = std::max<uint32_t>(1, std::min(n, inst.seq_left));
		emu88_render_float(inst.ctx, tmp, n);
		for (uint32_t k = 0; k < n; ++k) {
			inst.buf_l.push_back(tmp[2 * k]);
			inst.buf_r.push_back(tmp[2 * k + 1]);
		}
		frames -= n;
		if (Is8820()) {
			const uint32_t l = emu88_get_panel_leds(inst.ctx);
			if (inst.seq_len > 0 && inst.seq_pos % 2 == 1) inst.led_acc |= l; // released: map shown
			inst.led_win |= l;
			if ((inst.led_acc_frames += n) >= 1280) { // ~40 ms at 32 kHz
				inst.leds_shown     = inst.led_win;
				inst.led_win        = 0;
				inst.led_acc_frames = 0;
			}
		}
		if (inst.seq_len > 0 && (inst.seq_left = inst.seq_left > n ? inst.seq_left - n : 0) == 0) {
			const double rate = emu88_get_device_samplerate(inst.ctx);
			++inst.seq_pos;
			if (inst.seq_pos >= inst.seq_len) {
				if (!Is8820()) inst.applied_map = inst.seq_map;
				else if (const int shown = E8820ShownMap(inst.led_acc); shown >= 0) inst.applied_map = shown;
				inst.seq_len     = 0;
			} else if (inst.seq_pos % 2 == 1) { // release (switches the next step holds stay down)
				const int step = inst.seq_pos / 2;
				if (Is8820()) emu88_set_panel_buttons(inst.ctx, 0); // every press is released (same button again)
				else
					emu88_set_panel_buttons(inst.ctx, step + 1 < 4 && inst.seq_pos + 1 < inst.seq_len
					                                      ? inst.seq_mask[step] & inst.seq_mask[step + 1] : 0);
				inst.seq_left = static_cast<uint32_t>(rate * 0.35);
			} else { // next press
				emu88_set_panel_buttons(inst.ctx, inst.seq_mask[inst.seq_pos / 2]);
				inst.seq_left = static_cast<uint32_t>(rate * 0.15);
			}
		}
	}
}

// Start a (non-blocking) panel sequence towards `map`.
void NukedSc55::E88StartMapSequence(Instance& inst, const int map)
{
	if (!HasToneMap() && !Is88()) { // SC-8850: tone maps are part settings of its own panel
		inst.applied_map = map;
		return;
	}
	if (inst.seq_len > 0 || map == inst.applied_map) return;
	if (Is8820()) {
		// INST MAP steps 8820 -> 88 Pro -> 88 -> 55 -> 8820. A press while the map is not shown only
		// shows it. Closed loop: one press at a time; the map the unit then shows (read from its lamps
		// while the button is released) becomes applied_map, and the caller presses again until it is
		// the wanted one.
		inst.seq_mask[0] = kBtn8820InstMap;
		inst.seq_map  = -1;     // set from the lamps at the end of the step
		inst.led_acc  = 0;
		inst.seq_len  = 2;
		inst.seq_pos  = 0;
		inst.seq_left = static_cast<uint32_t>(emu88_get_device_samplerate(inst.ctx) * 0.15);
		emu88_set_panel_buttons(inst.ctx, inst.seq_mask[0]);
		return;
	}
	// The map buttons act on all parts only in ALL mode: enter it for the press and leave it
	// again, unless ALL was already on (the ALL view chosen on the panel stays)
	const bool all_on = (emu88_get_panel_leds(inst.ctx) & 1u) != 0;
	int k = 0;
	if (!all_on) inst.seq_mask[k++] = BtnAll;
	inst.seq_mask[k++] = E88MapKey(Is88(), inst.applied_map, map);
	if (!all_on) inst.seq_mask[k++] = BtnAll; // leave ALL mode again
	inst.seq_map  = map;
	inst.seq_len  = 2 * k; // press + release per button
	inst.seq_pos  = 0;
	inst.seq_left = static_cast<uint32_t>(emu88_get_device_samplerate(inst.ctx) * 0.15);
	emu88_set_panel_buttons(inst.ctx, inst.seq_mask[0]);
}

// Blocking variant (boot / background warmer only): renders until applied.
void NukedSc55::E88ApplyMapSync(Instance& inst, const int map)
{
	for (int round = 0; round < MapRounds() && inst.applied_map != map; ++round) {
		E88StartMapSequence(inst, map);
		while (inst.seq_len > 0) {
			E88RenderFrames(inst, inst.seq_left);
			inst.buf_l.clear();
			inst.buf_r.clear();
		}
	}
	while (inst.seq_len > 0) {
		E88RenderFrames(inst, inst.seq_left);
		inst.buf_l.clear();
		inst.buf_r.clear();
	}
}

// Let replayed MIDI reach the firmware: real MIDI transfer time (10 bits per
// byte at 31250 baud) plus settle time; the rendered audio is discarded.
void NukedSc55::E88Drain(Instance& inst, const size_t bytes, const double extra_seconds)
{
	const double secs = static_cast<double>(bytes) * 10.0 / 31250.0 + extra_seconds;
	E88RenderFrames(inst, static_cast<size_t>(render_sample_rate_hz * secs) + 1);
	inst.buf_l.clear();
	inst.buf_r.clear();
}
#endif

#ifdef NUKED_SC55_ENGINE_88PRO
// Lamps of unit 0's front panel (SC-88 Pro: ALL view; SC-8850, SC-88: all switches)
uint32_t NukedSc55::PanelLeds() const
{
	if (Is55E()) return ui_panel_leds.load(std::memory_order_relaxed); // SC-55: read in the audio thread
	std::unique_lock lock(units_mx, std::try_to_lock);
	if (!lock.owns_lock() || !lcd_ready.load() || instances.empty() || !instances[0].ctx) return 0;
	if (Is8820()) return ui_leds8820.load(std::memory_order_relaxed); // multiplexed: ORed over a short window
	if (IsLa()) {
		uint32_t leds = 0; // MIDI MESSAGE: every unit only lights for the notes it plays
		for (int i = 0; i < NumInstances(); ++i)
			if (instances[i].ctx && instances[i].booted->load(std::memory_order_acquire))
				leds |= emu88_get_panel_leds(instances[i].ctx);
		return leds;
	}
	return emu88_get_panel_leds(instances[0].ctx);
}

//----------------------------------------------------------------------------
// Front panel of unit 0 (SC-8850, SC-88, SC-88 Pro)
//----------------------------------------------------------------------------
// A DT1 for all units but unit 0 (which made the change) and for the state log.
void NukedSc55::E88Forward(const uint8_t port, const uint8_t* msg, const size_t size)
{
	const std::span<const uint8_t> m{msg, size};
	state_log.AddSysEx(m, port);
	const auto mask = router.RouteSysEx(m, port) & ~PolyRouter::Mask{1};
	QueueMidi(mask, msg, size, 0, port);
	log("%s panel: %zu bytes to the other units", ModelName(), size);
}

namespace {
constexpr uint32_t kBtn88Select = 1u << 25, kBtn88InstL = 1u << 3, kBtn88All = 1u << 6;
// Work RAM: MASTER TUNE (40 00 00..03 as a 16-bit value, 0x400 = 440 Hz) of the SC-88 / SC-88 Pro
constexpr uint32_t kRam88Tune = 0x8040, kRam88pTune = 0x5040;
constexpr double kPanel88Seconds = 0.6; // master tune is passed on until this long after the last switch
} // namespace

// Audio thread, before the GUI switches reach unit 0: ALL pressed while unit 0 asks
// "..., Sure?" confirms a panel function; the plugin repeats it on the other units.
void NukedSc55::E88PanelConfirm(const uint32_t buttons)
{
	auto& inst = instances[0];
	const uint32_t pressed = buttons & ~confirm_prev;
	confirm_prev           = buttons;
	if (buttons != 0)
		panel_used_until = render_frame_count + 1 + static_cast<uint64_t>(render_sample_rate_hz * kPanel88Seconds);
	if (!(pressed & kBtn88All) || !inst.ctx) return;
	uint8_t dd[80], cg[64];
	int on = 0;
	if (!emu88_get_display_memory(inst.ctx, 0, dd, cg, &on)) return;
	const std::string_view row(reinterpret_cast<const char*>(dd), 24);
	if (row.find("Sure?") == std::string_view::npos) return;
	static const uint8_t gm[]  = {0xf0, 0x7e, 0x7f, 0x09, 0x01, 0xf7};
	static const uint8_t md1[] = {0xf0, 0x41, 0x10, 0x42, 0x12, 0x00, 0x00, 0x7f, 0x00, 0x01, 0xf7};
	static const uint8_t md2[] = {0xf0, 0x41, 0x10, 0x42, 0x12, 0x00, 0x00, 0x7f, 0x01, 0x00, 0xf7};
	if (row.find("Init GM") != std::string_view::npos) {
		const int ports = state_log.DoubleModule() ? 2 : 1;
		for (uint8_t port = 0; port < ports; ++port) E88Forward(port, gm, sizeof(gm));
		UiResetParts();
	} else if (row.find("Mode1") != std::string_view::npos || row.find("Mode2") != std::string_view::npos) {
		const bool two = row.find("Mode2") != std::string_view::npos;
		E88Forward(0, two ? md2 : md1, sizeof(md1));
		system_mode = two ? 1 : 0; // SETUP menu mark follows
		UiResetParts();
	} else if (row.find("CM-64") != std::string_view::npos) {
		state_log.AddSysEx(StateLog::kCm64Marker, 0);
		for (int i = 1; i < NumInstances(); ++i)
			if (instances[i].awake) E88StartCm64(instances[i]);
		UiResetParts();
		log("%s panel: Initialize CM-64 on the other units", ModelName());
	}
}

// Panel sequence SELECT + INST < (Initialize CM-64), ALL (confirm) on another unit
void NukedSc55::E88StartCm64(Instance& inst)
{
	if (!inst.ctx) return;
	inst.seq_mask[0] = kBtn88Select; // SELECT held, then INST <
	inst.seq_mask[1] = kBtn88Select | kBtn88InstL;
	inst.seq_mask[2] = kBtn88All;
	inst.seq_len     = 6; // press + release per step, keeps the tone map
	inst.seq_pos     = 0;
	inst.seq_map     = inst.applied_map;
	inst.seq_left    = static_cast<uint32_t>(emu88_get_device_samplerate(inst.ctx) * 0.15);
	emu88_set_panel_buttons(inst.ctx, inst.seq_mask[0]);
}

// Blocking variant (wake / background warmer): renders until the function has run.
void NukedSc55::E88Cm64Sync(Instance& inst)
{
	while (inst.seq_len > 0) { // a tone map sequence still running
		E88RenderFrames(inst, inst.seq_left);
		inst.buf_l.clear();
		inst.buf_r.clear();
	}
	E88StartCm64(inst);
	while (inst.seq_len > 0) {
		E88RenderFrames(inst, inst.seq_left);
		inst.buf_l.clear();
		inst.buf_r.clear();
	}
	E88Drain(inst, 0, 0.3);
}

// MASTER TUNE changed in unit 0's menu -> DT1 to the other units and the state log
void NukedSc55::E88PanelTune()
{
	auto& inst = instances[0];
	if (!inst.ctx) return;
	uint8_t t[2] = {};
	emu88_peek_work_ram(inst.ctx, Is88() ? kRam88Tune : kRam88pTune, t, 2);
	if (t[0] == tune_seen[0] && t[1] == tune_seen[1]) return;
	tune_seen[0] = t[0];
	tune_seen[1] = t[1];
	if (render_frame_count >= panel_used_until) return; // from the host: every unit has it
	const int tune = t[0] << 8 | t[1];
	uint8_t m[14] = {0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x00, 0x00,
	                 static_cast<uint8_t>(tune >> 12 & 15), static_cast<uint8_t>(tune >> 8 & 15),
	                 static_cast<uint8_t>(tune >> 4 & 15), static_cast<uint8_t>(tune & 15), 0, 0xf7};
	int sum = 0;
	for (int k = 5; k < 12; ++k) sum += m[k];
	m[12] = static_cast<uint8_t>((128 - (sum & 0x7f)) & 0x7f);
	E88Forward(0, m, sizeof(m));
}

namespace {
// SC-88 (control ROM 1.01, the only one the builder accepts): switch bits (88emu sc88types.h)
constexpr uint32_t kBtn88Eq      = 1u << 1;
constexpr uint32_t kBtn88InstMap = 1u << 2;
constexpr uint32_t kBtn88MidiCh  = (1u << 8) | (1u << 9);
// Work RAM: the panel-edit log, a ring of 256 bytes, and its write pointer (big endian).
// Entry: 4 bytes [b0 b1 b2 b3]; GS parameter when b1 = 0x6n: address 40/50 (b0 bit 4 = port B),
// n(b0 & 0x0f), b2, value b3; with b0 bit 6 the entry carries b3 data bytes after it (padded to
// 4). Panel states without a GS parameter (ALL + MUTE, ALL + EQ, ...) use other b1 values.
constexpr uint32_t kRam88EditLog   = 0x03c2;
constexpr uint32_t kRam88EditWrite = 0x03c0;
constexpr int kRam88EditSize       = 0x100;
constexpr uint32_t kRam88PanelFlags = 0xc06a; // bit 0: ALL + MUTE (everything muted)
// SC-88 Pro (control ROM 1.02): switch bits (88emu Sc88ProButton). In ALL mode INSTRUMENT
// and MIDI CH change states of the whole unit without a GS parameter (all instruments,
// device ID), which could not be passed on; they are not given to the firmware there.
constexpr uint32_t kBtn88pInst   = (1u << 3) | (1u << 4);
constexpr uint32_t kBtn88pMidiCh = (1u << 8) | (1u << 9);
// The same panel-edit log as on the SC-88 (same entry format), a ring of 400 bytes
// (measured: the write pointer runs from 02C4 to 0454 and starts again at 02C4).
constexpr uint32_t kRam88pEditLog   = 0x02c4;
constexpr uint32_t kRam88pEditWrite = 0x02c0;
constexpr int kRam88pEditSize       = 0x190;
constexpr int kRam88MaxEditSize     = std::max(kRam88EditSize, kRam88pEditSize);
} // namespace

namespace {
// SC-8850 switches (88emu Sc8850Button bits) that never edit a parameter: PART < >, EXIT,
// SHIFT, SOLO, MUTE (taken from the work RAM, E88PanelMutes), PREVIEW
constexpr uint32_t kBtn8850NoEdit = (1u << 1) | (1u << 2) | (1u << 7) | (1u << 9) | (1u << 10) | (1u << 11) | (1u << 20);
constexpr uint32_t kBtn8850Enter  = 1u << 8;
constexpr uint32_t kLed8850Drum   = 1u << 1;
} // namespace

// Audio thread, start of a block: GUI switches (and the SC-8850's VALUE detents) to unit 0
void NukedSc55::E88PanelInput()
{
	auto& inst = instances[0];
	if (!inst.ctx) return;
	uint32_t buttons = ui_panel_buttons.load(std::memory_order_relaxed);
	if (Is88() || Is88Pro()) E88PanelConfirm(buttons);
	if (Is88()) {
	// In ALL mode, EQ, INST MAP and MIDI CH change panel states of the whole unit that have no
	// GS parameter (EQ off for everything, all tone maps, device ID) and could not be passed on.
	// EQ is applied as the EQ switch of all 32 parts instead; the others stay on unit 0's panel.
	const uint32_t pressed = buttons & ~gui_buttons;
	gui_buttons            = buttons;
	if (inst.seq_len > 0) { // a panel sequence of the plugin (tone map) has the switches
		applied_buttons = ~0u;
		return;
	}
	if (emu88_get_panel_leds(inst.ctx) & 1u) {
		if (pressed & kBtn88Eq) {
			all_eq_on = !all_eq_on;
			for (int part = 0; part < NumParts(); ++part) {
				const int x = part % 16, block = x == 9 ? 0 : (x < 9 ? x + 1 : x);
				uint8_t msg[11] = {0xf0, 0x41, 0x10, 0x42, 0x12, static_cast<uint8_t>(part < 16 ? 0x40 : 0x50),
				                   static_cast<uint8_t>(0x40 | block), 0x20, all_eq_on ? uint8_t(1) : uint8_t(0), 0, 0xf7};
				int sum = 0;
				for (int k = 5; k < 9; ++k) sum += msg[k];
				msg[9] = static_cast<uint8_t>((128 - (sum & 0x7f)) & 0x7f);
				E88SendAll(0, msg, sizeof(msg));
			}
		}
		buttons &= ~(kBtn88Eq | kBtn88InstMap | kBtn88MidiCh);
	}
	if (buttons == applied_buttons) return;
	emu88_set_panel_buttons(inst.ctx, buttons);
	applied_buttons = buttons;
	} else if (Is88Pro()) {
	// A panel sequence of the plugin (tone map, ALL, PART) has the switches; held ones follow it
	if (inst.seq_len > 0) {
		applied_buttons = ~0u;
		return;
	}
	if (emu88_get_panel_leds(inst.ctx) & 1u) buttons &= ~(kBtn88pInst | kBtn88pMidiCh);
	if (buttons == applied_buttons) return;
	emu88_set_panel_buttons(inst.ctx, buttons);
	applied_buttons = buttons;
	} else { // SC-8850
	const int detents = ui_encoder.exchange(0);
	if (buttons == applied_buttons && detents == 0) return;
	const uint32_t pressed = buttons & ~applied_buttons;
	if (buttons != applied_buttons) {
		emu88_set_panel_buttons(inst.ctx, buttons);
		applied_buttons = buttons;
	}
	if (detents != 0) emu88_turn_panel_encoder(inst.ctx, std::clamp(detents, -64, 63));
	panel_frame = render_frame_count;
	// Only input that can edit parameters starts a read-back pass, and the pass reads only
	// what that input can have changed: the data requests go through unit 0's MIDI input
	// and delay the host's notes there while they are answered (Issue #13).
	if ((pressed & ~kBtn8850NoEdit) != 0 || detents != 0) {
		uint8_t cur = 0;
		emu88_peek_work_ram(inst.ctx, kRam8850CurPart, &cur, 1);
		if (cur < NumParts()) sync_parts |= uint64_t{1} << cur;
		sync_drums |= (emu88_get_panel_leds(inst.ctx) & kLed8850Drum) != 0;
		sync_full |= (pressed & kBtn8850Enter) != 0;
		sync_dirty = true;
	}
	}
}

//----------------------------------------------------------------------------
// SC-88 / SC-88 Pro front panel: synchronisation of panel edits
//----------------------------------------------------------------------------
// A DT1 for all units (unit 0 included) and the state log.
void NukedSc55::E88SendAll(const uint8_t port, const uint8_t* msg, const size_t size)
{
	const std::span<const uint8_t> m{msg, size};
	state_log.AddSysEx(m, port);
	QueueMidi(router.RouteSysEx(m, port), msg, size, 0, port);
}

// New entries of unit 0's panel-edit log -> DT1 to the other units and the state log
void NukedSc55::E88EditPump()
{
	auto& inst = instances[0];
	if (!inst.ctx) return;
	// the panel-edit log of this device
	const uint32_t kRam88EditLog   = Is88() ? ::kRam88EditLog : kRam88pEditLog;
	const uint32_t kRam88EditWrite = Is88() ? ::kRam88EditWrite : kRam88pEditWrite;
	const int kRam88EditSize       = Is88() ? ::kRam88EditSize : kRam88pEditSize;
	uint8_t wp[2] = {};
	emu88_peek_work_ram(inst.ctx, kRam88EditWrite, wp, 2);
	const int w = wp[0] << 8 | wp[1];
	if (w < static_cast<int>(kRam88EditLog) || w >= static_cast<int>(kRam88EditLog) + kRam88EditSize) return;
	if (edit_cursor < 0) edit_cursor = w;
	if (w == edit_cursor) return;
	uint8_t ring[kRam88MaxEditSize];
	emu88_peek_work_ram(inst.ctx, kRam88EditLog, ring, static_cast<uint32_t>(kRam88EditSize));
	int pos   = edit_cursor - static_cast<int>(kRam88EditLog);
	int avail = (w - edit_cursor + kRam88EditSize) % kRam88EditSize;
	const auto at = [&](int k) { return ring[(pos + k) % kRam88EditSize]; };
	// A tone map sequence logs the map / tone of the parts it changes; every unit runs its own
	if (inst.seq_len > 0 && inst.seq_map != inst.applied_map) {
		edit_cursor = w;
		return;
	}
	while (avail >= 4) {
		const uint8_t b0 = at(0), b1 = at(1), b2 = at(2), b3 = at(3);
		const bool multi = (b0 & 0x40) != 0;
		const int size   = multi ? 4 + ((b3 + 3) & ~3) : 4;
		if (size > avail) break; // not complete yet
		if ((b1 & 0xf0) == 0x60 && (!multi || (b3 >= 1 && b3 <= 16))) {
			uint8_t msg[32] = {0xf0, 0x41, 0x10, 0x42, 0x12, static_cast<uint8_t>(0x40 | (b0 & 0x10)),
			                   static_cast<uint8_t>(((b1 & 0x0f) << 4) | (b0 & 0x0f)), b2};
			size_t k = 8;
			bool ok  = true;
			for (int i = 0; i < (multi ? b3 : 1); ++i) {
				const uint8_t v = multi ? at(4 + i) : b3;
				ok &= v < 0x80; // 0x80: no change (a limit was reached)
				msg[k++] = v;
			}
			int sum = 0;
			for (size_t i = 5; i < k; ++i) sum += msg[i];
			msg[k++] = static_cast<uint8_t>((128 - (sum & 0x7f)) & 0x7f);
			msg[k++] = 0xf7;
			if (ok) E88Forward(0, msg, k);
		}
		pos = (pos + size) % kRam88EditSize;
		avail -= size;
	}
	edit_cursor = static_cast<int>(kRam88EditLog) + pos;
}

//----------------------------------------------------------------------------
// SC-8850 front panel (unit 0) and its synchronisation with the other units
//----------------------------------------------------------------------------
// The GUI operates unit 0's own panel, so every firmware menu works. Panel edits stay
// on unit 0; they are read back with GS data requests (RQ1) once the panel has been idle
// for a moment and passed on to the other units and the state log (sleeping units) as
// DT1 messages, only what changed since the last read. MUTE and SOLO are panel states
// without GS parameters: they are read from unit 0's work RAM and applied to all units.
namespace {
// Firmware work RAM (program "SC-GS 1.00", the only one the builder accepts): one record
// of 0x450 bytes per part, in firmware order (A10, A01..A09, A11..A16, B10, B01, ...).
constexpr uint32_t kRam8850PartRec  = 0x0103BA12; // bit 1 of the first byte clear = MUTE
constexpr uint32_t kRam8850PartSize = 0x450;
constexpr uint32_t kRam8850SoloGate = 0x79;       // 0 while another part is soloed (else 0x7F)
int Fw8850PartIndex(const int part)
{
	const int c = part % 16;
	return part / 16 * 16 + (c == 9 ? 0 : (c < 9 ? c + 1 : c));
}
int GsBlockOfChannel(const int c) { return c == 9 ? 0 : (c < 9 ? c + 1 : c); } // 40 1x: x of part c+1
size_t SyncIndex(const int port, const int a0, const int a1, const int a2)
{
	return ((static_cast<size_t>(port) * 2 + static_cast<size_t>(a0 - 0x40)) * 128 + a1) * 128 + a2;
}
constexpr uint32_t kSyncMaxOutstanding = 4;   // more requests at once overflow the firmware
} // namespace

bool NukedSc55::GetLcdDots(uint8_t* dots, const size_t size, bool& on)
{
	std::unique_lock lock(units_mx, std::try_to_lock);
	if (!lock.owns_lock() || !lcd_ready.load() || instances.empty() || !instances[0].ctx) return false;
	int w = 0, h = 0, o = 0;
	if (!emu88_get_display_pixels(instances[0].ctx, 0, dots, size, &w, &h, &o)) return false;
	on = o != 0;
	if (w != kLcdW || h != kLcdH) return false;
	if (on && ui_dots_on.load() && size >= static_cast<size_t>(kLcdW * kLcdH)) {
		// Level meters of the play screen: 16 bars, 5 dots wide every 6 dots from x 49, the
		// bottom row (y 47) always lit. Other screens (menus) keep their own picture.
		constexpr int X0 = 49, Y0 = 15, YB = 47;
		bool meters = true;
		for (int c = 0; c < 16 && meters; ++c) {
			for (int k = 0; k < 6; ++k) {
				const bool lit = dots[YB * kLcdW + X0 + c * 6 + k] != 0;
				if (lit != (k < 5) && !(c == 15 && k == 5)) meters = false;
			}
		}
		if (meters) {
			// 16 x 16 bitmap on the meter area: a column = one bar (5 dots), a row = 2 dots
			for (int y = Y0; y <= YB; ++y)
				std::memset(dots + y * kLcdW + X0, 0, 16 * 6 - 1);
			for (int r = 0; r < 16; ++r) {
				const uint16_t bits = ui_dots[r].load(std::memory_order_relaxed);
				for (int c = 0; c < 16; ++c) {
					if (!(bits & (0x8000u >> c))) continue;
					for (int dy = 0; dy < 2; ++dy)
						std::memset(dots + (Y0 + r * 2 + dy) * kLcdW + X0 + c * 6, 1, 5);
				}
			}
		}
	}
	return true;
}

// Audio thread: GS dot display messages (Roland, model 45, DT1). Address 10 0n xx: page
// 2(n-1) + (xx >= 40) with the byte at xx & 3F; byte i = row i % 16, columns 5(i / 16) ..
// +4 from bit 4 down. 10 20 00 v: show page v (1..10), 0 = back to the meters.
void NukedSc55::DotSysEx(const std::span<const uint8_t> msg)
{
	if (msg.size() < 11 || msg[0] != 0xf0 || msg[1] != 0x41 || msg[3] != 0x45 || msg[4] != 0x12 ||
	    msg[5] != 0x10 || msg.back() != 0xf7)
		return;
	const size_t n = msg.size() - 10; // data bytes (without address, checksum, F7)
	const uint8_t a1 = msg[6], a2 = msg[7];
	if (a1 >= 0x01 && a1 <= 0x05) {
		const int page = (a1 - 1) * 2 + (a2 >> 6);
		auto& rows    = dot_pages[page];
		for (size_t k = 0; k < n; ++k) {
			const size_t i = (a2 & 0x3f) + k;
			if (i >= 64) break;
			const int row = static_cast<int>(i % 16), first = static_cast<int>(i / 16) * 5;
			for (int b = 0; b < 5 && first + b < 16; ++b) {
				const uint16_t bit = 0x8000u >> (first + b);
				if (msg[8 + k] & (0x10 >> b)) rows[row] |= bit;
				else rows[row] &= static_cast<uint16_t>(~bit);
			}
		}
		if (page == dot_page) DotShow(true);
	} else if (a1 == 0x20 && a2 == 0x00 && n >= 1) {
		const int v = msg[8];
		if (v == 0) {
			DotShow(false);
		} else if (v <= 10) {
			dot_page = v - 1;
			DotShow(true);
		}
	}
}

void NukedSc55::DotShow(const bool on)
{
	if (on) {
		for (int r = 0; r < 16; ++r) ui_dots[r].store(dot_pages[dot_page][r], std::memory_order_relaxed);
		dot_until = render_frame_count + 1 +
		            static_cast<uint64_t>(kDotShowSeconds * (render_sample_rate_hz > 0 ? render_sample_rate_hz : 32000.0));
	} else {
		dot_until = 0;
	}
	ui_dots_on.store(on);
}


// Queue the data requests of one pass: system and effects first, then the part shown on
// the panel, then the other parts and both drum maps. At boot everything; after panel input
// only the parts shown while editing (all after ENTER) and the drum maps if DRUM was open.
void NukedSc55::E88SyncStart(const bool boot)
{
	sync_queue.clear();
	const auto add = [&](int port, int a0, int a1, int a2, int n) {
		sync_queue.push_back({static_cast<uint8_t>(port), static_cast<uint8_t>(a0), static_cast<uint8_t>(a1),
		                      static_cast<uint8_t>(a2), static_cast<uint8_t>(n)});
	};
	const auto add_part = [&](int part) {
		const int port = part / 16, x = GsBlockOfChannel(part % 16);
		add(port, 0x40, 0x10 | x, 0x00, 0x26); // tone .. delay send
		add(port, 0x40, 0x10 | x, 0x2a, 1);
		add(port, 0x40, 0x10 | x, 0x2c, 1);
		add(port, 0x40, 0x10 | x, 0x30, 9);    // tone modify
		add(port, 0x40, 0x10 | x, 0x40, 12);   // scale tuning
		add(port, 0x40, 0x10 | x, 0x60, 1);
		for (int k = 0; k < 6; ++k) add(port, 0x40, 0x20 | x, k * 0x10, 11); // controllers
		add(port, 0x40, 0x40 | x, 0x00, 2);    // tone maps
		add(port, 0x40, 0x40 | x, 0x20, 3);    // EQ, output, EFX assign
	};
	add(0, 0x40, 0x00, 0x00, 7);    // master tune, volume, key shift, pan
	add(0, 0x40, 0x01, 0x00, 0x10); // patch name
	add(0, 0x40, 0x01, 0x30, 0x11); // reverb, chorus
	add(0, 0x40, 0x01, 0x50, 0x0b); // delay
	add(0, 0x40, 0x02, 0x00, 4);    // EQ
	add(0, 0x40, 0x03, 0x00, 0x20); // EFX
	int cur = 0;
	if (!boot && instances[0].ctx) {
		uint8_t v = 0;
		emu88_peek_work_ram(instances[0].ctx, kRam8850CurPart, &v, 1);
		cur = (v < NumParts()) ? v : 0;
	}
	const bool all = boot || sync_full;
	add_part(cur);
	for (int part = 0; part < NumParts(); ++part)
		if (part != cur && (all || (sync_parts & (uint64_t{1} << part)))) add_part(part);
	if (all || sync_drums)
		for (int map = 0; map < 2; ++map)
			for (int prm = 1; prm <= 9; ++prm) add(0, 0x41, map * 0x10 + prm, 0x00, 0x80); // drum setup
	sync_parts = 0;
	sync_drums = sync_full = false;
	std::reverse(sync_queue.begin(), sync_queue.end()); // sent from the back
}

// Record the tone map bytes of a part and update the SETUP menu's "mixed" state: true as soon
// as a part differs from its baseline (the map the plug-in last set for all parts).
void NukedSc55::E88MapTrack(const int part, const int value, const bool baseline)
{
	if (part < 0 || part >= NumParts()) return;
	map_cur[part] = static_cast<int16_t>(value);
	if (baseline || map_ref[part] < 0) map_ref[part] = static_cast<int16_t>(value);
	bool mixed = false;
	for (int i = 0; i < NumParts(); ++i)
		mixed |= map_ref[i] >= 0 && map_cur[i] >= 0 && map_ref[i] != map_cur[i];
	ui_map_mixed.store(mixed, std::memory_order_relaxed);
}

// Audio thread, every block: the map the SETUP menu marks. While all parts follow the map chosen for
// them, that one; after INST MAP has changed a part, the map of the part shown on the panel
// (tone map bytes 40 4x 00..01: Bank Select LSB, or 0 = the INST MAP map 1..4 = SC-55 .. SC-8850).
void NukedSc55::E88MapShown()
{
	int shown = tone_map.load();
	if (ui_map_mixed.load(std::memory_order_relaxed) && !instances.empty() && instances[0].ctx) {
		uint8_t cur = 0;
		emu88_peek_work_ram(instances[0].ctx, kRam8850CurPart, &cur, 1);
		if (cur < NumParts() && map_cur[cur] >= 0) {
			const int lsb = map_cur[cur] >> 8, inst = map_cur[cur] & 0xff;
			const int m   = (lsb != 0 ? lsb : inst) - 1;
			if (m >= 0 && m <= MaxToneMap()) shown = m;
		}
	}
	ui_map_shown.store(shown, std::memory_order_relaxed);
}

// Compare an answer with what the other units are known to have and pass on the changes.
void NukedSc55::E88SyncAnswer(const SyncReq& req, const uint8_t* data, const int n, const bool forward)
{
	const bool part_block = req.a0 == 0x40 && req.a1 >= 0x10;
	int part              = -1;
	if (part_block) {
		const int x = req.a1 & 0x0f;
		part        = req.port * 16 + (x == 0 ? 9 : (x <= 9 ? x - 1 : x));
	}
	// Tone map of the part (INST MAP sets it per part): the baseline read after the menu pick only
	// records it; later answers show whether the panel changed a part away from it (Issue #133).
	const bool map_bytes = part_block && (req.a1 & 0xf0) == 0x40 && req.a2 == 0x00 && n >= 2;
	if (map_bytes && req.map_probe) {
		for (int i = 0; i < 2; ++i) sync_base[SyncIndex(req.port, req.a0, req.a1, req.a2 + i)] = data[i];
		E88MapTrack(part, data[0] << 8 | data[1], true);
		return; // the menu already sent this map to every unit
	}
	if (forward && req.tries < 3) {
		// The host may have changed the same parameters while the answer was on its way: then
		// the answer can be older than what all units have now, so ask again a little later.
		const uint64_t window = 3200; // 0.1 s
		const auto recent     = [&](uint64_t f) { return f != 0 && f + window > render_frame_count; };
		if (recent(host_change[kMaxParts]) || (part >= 0 && recent(host_change[part]))) {
			SyncReq again = req;
			++again.tries;
			sync_queue.insert(sync_queue.begin(), again);
			return;
		}
	}
	if (map_bytes) E88MapTrack(part, data[0] << 8 | data[1], !forward); // boot: baseline
	std::array<bool, 128> send{};
	bool any = false;
	for (int i = 0; i < n && req.a2 + i < 128; ++i) {
		const size_t idx = SyncIndex(req.port, req.a0, req.a1, req.a2 + i);
		if (sync_base[idx] != data[i]) send[i] = any = true;
		sync_base[idx] = data[i];
	}
	if (!any || !forward) return;
	// Multi-byte parameters are only written as a whole (master tune, tone number, fine tune,
	// EFX type): a changed byte takes the other bytes of its parameter along.
	const auto param_of = [&](int a, int& from, int& to) {
		from = to = a;
		if (req.a0 != 0x40) return;
		if (req.a1 == 0x00 && a <= 0x03) from = 0x00, to = 0x03;
		else if (req.a1 == 0x03 && a <= 0x02) from = 0x00, to = 0x02;
		else if ((req.a1 & 0xf0) == 0x10 && a <= 0x01) from = 0x00, to = 0x01;
		else if ((req.a1 & 0xf0) == 0x10 && (a == 0x17 || a == 0x18)) from = 0x17, to = 0x18;
		else if ((req.a1 & 0xf0) == 0x40 && a <= 0x01) from = 0x00, to = 0x01; // tone map, tone map-0
	};
	for (int i = 0; i < n && req.a2 + i < 128; ++i) {
		if (!send[i]) continue;
		int from, to;
		param_of(req.a2 + i, from, to);
		for (int a = std::max(from, static_cast<int>(req.a2)); a <= to && a - req.a2 < n; ++a) send[a - req.a2] = true;
	}
	// An effect type or macro sets the defaults of the following parameters: resend those too
	const auto keep_group = [&](int from, int to) {
		const int f = from - req.a2;
		if (f < 0 || f >= n || !send[f]) return;
		for (int a = from; a <= to && a - req.a2 < n; ++a) send[a - req.a2] = true;
	};
	if (req.a0 == 0x40 && req.a1 == 0x01) {
		keep_group(0x30, 0x37); // reverb macro
		keep_group(0x38, 0x40); // chorus macro
		keep_group(0x50, 0x5a); // delay macro
	} else if (req.a0 == 0x40 && req.a1 == 0x03) {
		keep_group(0x00, 0x7f); // EFX type
		keep_group(0x01, 0x7f);
	}
	uint8_t msg[128 + 10];
	for (int i = 0; i < n && req.a2 + i < 128;) {
		if (!send[i]) { ++i; continue; }
		int j = i;
		while (j < n && req.a2 + j < 128 && send[j]) ++j;
		const uint8_t addr[3] = {req.a0, req.a1, static_cast<uint8_t>(req.a2 + i)};
		size_t k = 0;
		for (uint8_t b : {0xf0, 0x41, 0x10, 0x42, 0x12}) msg[k++] = b;
		int sum = 0;
		for (uint8_t b : addr) { msg[k++] = b; sum += b; }
		for (int m = i; m < j; ++m) { msg[k++] = data[m]; sum += data[m]; }
		msg[k++] = static_cast<uint8_t>((128 - (sum & 0x7f)) & 0x7f);
		msg[k++] = 0xf7;
		E88Forward(req.port, msg, k);
		i = j;
	}
	// INST MAP (Issue #17): the firmware keeps a tone map written by DT1 pending until the part
	// selects its tone again, so the tone number (read earlier in the same pass) follows the map.
	if (req.a0 == 0x40 && (req.a1 & 0xf0) == 0x40 && req.a2 == 0x00 && n >= 2 && send[0]) {
		const int bank = sync_base[SyncIndex(req.port, 0x40, 0x10 | (req.a1 & 0x0f), 0x00)];
		const int prog = sync_base[SyncIndex(req.port, 0x40, 0x10 | (req.a1 & 0x0f), 0x01)];
		if (bank >= 0 && prog >= 0) {
			uint8_t tone[12] = {0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, static_cast<uint8_t>(0x10 | (req.a1 & 0x0f)), 0x00,
			                    static_cast<uint8_t>(bank), static_cast<uint8_t>(prog), 0, 0xf7};
			int sum = 0;
			for (int k = 5; k < 10; ++k) sum += tone[k];
			tone[10] = static_cast<uint8_t>((128 - (sum & 0x7f)) & 0x7f);
			E88Forward(req.port, tone, sizeof(tone));
		}
	}
}


// Collect answers, keep requests flowing, start a pass after panel input.
void NukedSc55::E88SyncPump(Instance& inst, const bool forward, const uint64_t now)
{
	if (!inst.ctx || sync_base.empty()) return;
	uint8_t buf[2048];
	for (size_t got; (got = emu88_read_midi_out(inst.ctx, buf, sizeof(buf))) > 0;)
		sync_in.insert(sync_in.end(), buf, buf + got);
	size_t pos = 0;
	for (;;) {
		const auto b = std::find(sync_in.begin() + static_cast<std::ptrdiff_t>(pos), sync_in.end(), 0xf0);
		const auto e = std::find(b, sync_in.end(), 0xf7);
		if (e == sync_in.end()) {
			pos = static_cast<size_t>(b - sync_in.begin());
			break;
		}
		const uint8_t* m = &*b;
		const auto len   = static_cast<size_t>(e - b) + 1;
		if (len >= 10 && m[1] == 0x41 && m[3] == 0x42 && m[4] == 0x12) {
			for (auto it = sync_outstanding.begin(); it != sync_outstanding.end(); ++it) {
				if (it->a0 == m[5] && it->a1 == m[6] && it->a2 == m[7]) {
					const SyncReq req = *it;
					sync_outstanding.erase(it);
					E88SyncAnswer(req, m + 8, static_cast<int>(len - 10), forward);
					break;
				}
			}
		}
		pos = static_cast<size_t>(e - sync_in.begin()) + 1;
	}
	sync_in.erase(sync_in.begin(), sync_in.begin() + static_cast<std::ptrdiff_t>(std::min(pos, sync_in.size())));
	if (sync_in.size() > 8192) sync_in.clear();
	// unanswered (address not readable on this firmware): give up after 0.25 s
	std::erase_if(sync_outstanding, [&](const SyncReq& r) { return now > r.sent_frame + 8000; });
	// the map for all parts was just sent (SETUP menu): once the firmware has applied it, read every
	// part's tone map as the new baseline for the "mixed" check
	if (forward && map_probe_pending && now >= map_probe_at && sync_queue.empty() && sync_outstanding.empty()) {
		map_probe_pending = false;
		for (int part = NumParts() - 1; part >= 0; --part) {
			SyncReq r{static_cast<uint8_t>(part / 16), 0x40, static_cast<uint8_t>(0x40 | GsBlockOfChannel(part % 16)), 0x00, 2};
			r.map_probe = true;
			sync_queue.push_back(r);
		}
	}
	// a new pass 0.4 s after the last panel input
	if (forward && sync_dirty && sync_queue.empty() && sync_outstanding.empty() && now > panel_frame + 12800) {
		sync_dirty = false;
		E88SyncStart(false);
	}
	while (!sync_queue.empty() && sync_outstanding.size() < kSyncMaxOutstanding) {
		SyncReq r = sync_queue.back();
		sync_queue.pop_back();
		uint8_t m[13] = {0xf0, 0x41, 0x10, 0x42, 0x11, r.a0, r.a1, r.a2, 0x00,
		                 static_cast<uint8_t>(r.size >> 7), static_cast<uint8_t>(r.size & 0x7f), 0, 0xf7};
		int sum = 0;
		for (int k = 5; k < 11; ++k) sum += m[k];
		m[11] = static_cast<uint8_t>((128 - (sum & 0x7f)) & 0x7f);
		emu88_parse_stream_on_port(inst.ctx, r.port, m, sizeof(m));
		r.sent_frame = now;
		sync_outstanding.push_back(r);
	}
}

// Boot of unit 0: read everything once (nothing to pass on yet).
void NukedSc55::E88SyncBoot(Instance& inst)
{
	sync_base.assign(static_cast<size_t>(NumPorts()) * 2 * 128 * 128, -1);
	map_ref.fill(-1);
	map_cur.fill(-1);
	map_probe_pending = false;
	ui_map_mixed.store(false, std::memory_order_relaxed);
	sync_in.clear();
	sync_outstanding.clear();
	host_change.fill(0);
	sync_dirty      = false;
	sync_parts      = 0;
	sync_drums = sync_full = false;
	applied_buttons = 0;
	emu88_capture_midi_out(inst.ctx, 1);
	E88SyncStart(true);
	uint64_t now = 0;
	for (int k = 0; k < 6 * 32000 / 64 && (!sync_queue.empty() || !sync_outstanding.empty()); ++k) {
		E88RenderFrames(inst, 64);
		inst.buf_l.clear();
		inst.buf_r.clear();
		now += 64;
		E88SyncPump(inst, false, now);
	}
	int known = 0;
	for (const auto v : sync_base) known += v >= 0;
	log("SC-8850: %d panel parameters read in %.2f s (device time)", known, now / 32000.0);
}

// SC-8850: MUTE / SOLO of unit 0's panel -> mute mask of all units; SC-88: ALL + MUTE
void NukedSc55::E88PanelMutes()
{
	auto& inst = instances[0];
	if (!inst.ctx) return;
	if (Is88()) {
		uint8_t flags = 0;
		emu88_peek_work_ram(inst.ctx, kRam88PanelFlags, &flags, 1);
		mute_mask.store((flags & 1u) ? ~uint64_t{0} >> (64 - NumParts()) : 0, std::memory_order_relaxed);
		return;
	}
	uint64_t mask = 0;
	for (int part = 0; part < NumParts(); ++part) {
		const uint32_t rec = kRam8850PartRec + static_cast<uint32_t>(Fw8850PartIndex(part)) * kRam8850PartSize;
		uint8_t flags = 0xff, gate = 0x7f;
		emu88_peek_work_ram(inst.ctx, rec, &flags, 1);
		emu88_peek_work_ram(inst.ctx, rec + kRam8850SoloGate, &gate, 1);
		if (!(flags & 2) || gate == 0) mask |= uint64_t{1} << part;
	}
	mute_mask.store(mask, std::memory_order_relaxed);
}
#endif

//----------------------------------------------------------------------------
// Background warmer
//----------------------------------------------------------------------------
void NukedSc55::StartWarmer()
{
	StopWarmer();
	warmer_quit     = false;
	warmer_jobs.clear();
	warmer_thread   = std::thread([this] { WarmerLoop(); });
}

void NukedSc55::StopWarmer()
{
	if (!warmer_thread.joinable()) return;
	{
		std::lock_guard lk(warmer_mutex);
		warmer_quit = true;
	}
	warmer_cv.notify_all();
	warmer_thread.join();
}

void NukedSc55::ReplayInto(Instance& inst, const std::vector<StateLog::Entry>& entries)
{
#ifdef NUKED_SC55_ENGINE_88PRO
	E88ApplyMapSync(inst, tone_map.load());
	size_t bytes = 0;
	for (const auto& e : entries) {
		if ((Is88() || Is88Pro()) && StateLog::IsCm64Marker(e.bytes)) {
			E88Drain(inst, bytes, 0.005);
			bytes = 0;
			E88Cm64Sync(inst);
			continue;
		}
		emu88_parse_stream_on_port(inst.ctx, e.port, e.bytes.data(), static_cast<uint32_t>(e.bytes.size()));
		bytes += e.bytes.size();
		if (e.is_reset) {
			E88Drain(inst, bytes, ResetSettleSeconds(e));
			bytes = 0;
		}
	}
	E88Drain(inst, bytes, 0.005);
	return;
#endif
	const auto step_until_drained = [&](double extra_seconds) {
		DrainUnit(inst);
		const auto target = inst.buf_l.size() +
		                    static_cast<size_t>(render_sample_rate_hz * extra_seconds);
		while (inst.buf_l.size() < target) StepUnit(inst);
		inst.buf_l.clear();
		inst.buf_r.clear();
	};
	for (const auto& e : entries) {
		PostToUnit(inst, std::span{e.bytes.data(), e.bytes.size()});
		if (e.is_reset) step_until_drained(0.06);
	}
	step_until_drained(0.005);
}

void NukedSc55::WarmerLoop()
{
	for (;;) {
		WarmJob job;
		{
			std::unique_lock lk(warmer_mutex);
			warmer_cv.wait(lk, [&] { return warmer_quit || !warmer_jobs.empty(); });
			if (warmer_quit) return;
			job = std::move(warmer_jobs.front());
			warmer_jobs.pop_front();
		}
		auto& inst = instances[job.instance];
#ifdef NUKED_SC55_ENGINE_88PRO
		// A unit may still be booting in the background: wait for it here, not in the audio thread.
		// The job (entries up to target_seq) was fixed when it was scheduled, so the result does not
		// depend on how long the boot takes.
		while (!inst.booted->load(std::memory_order_acquire)) {
			{
				std::lock_guard lk(warmer_mutex);
				if (warmer_quit) return;
			}
			std::this_thread::sleep_for(std::chrono::microseconds(500));
		}
#endif
		ReplayInto(inst, job.entries);
		inst.sleep_seq = job.target_seq;
		inst.warming->fetch_sub(1, std::memory_order_release);
	}
}

// Audio thread, after rendering: hand the lowest sleeping (allowed) instance
// that is behind the state log to the warmer. Never blocks (try_lock).
void NukedSc55::ScheduleWarming()
{
	static const bool disabled = !get_env_var("NUKED_SC55_NO_WARMER").empty(); // tests
	if (disabled) return;
	if (render_frame_count < warmer_next_frame) return;
	warmer_next_frame = render_frame_count +
	                    static_cast<uint64_t>(render_sample_rate_hz * 0.25);

	// Only the next two sleeping instances (waking goes lowest first)
	int cand = -1, considered = 0;
	for (int i = 0; i < NumInstances() && i < router.Allowed() && considered < 2; ++i) {
		const auto& inst = instances[i];
		if (inst.awake) continue;
		++considered;
#ifndef NUKED_SC55_ENGINE_88PRO
		if (inst.warming->load(std::memory_order_acquire)) return; // one at a time
#endif
#ifdef NUKED_SC55_ENGINE_88PRO
		// Still booting in the background: if it needs warming now, the job is handed over all
		// the same and the warmer waits for the boot (the audio thread never does), so the warming
		// sequence (and therefore the output) is exactly that of a unit booted in Activate().
		// Its map is set by the replay; until booted only the boot thread touches the unit.
		// The decision uses sched_seq (what the jobs already handed over will have replayed), not
		// the real progress of the warmer, so the schedule does not depend on how long a boot or
		// a replay takes: it is the one a synchronous warmer would produce.
		// (applied_map belongs to the boot thread / warmer while the unit boots or a job is waiting)
		const bool map_stale = inst.booted->load(std::memory_order_acquire) &&
		                       inst.warming->load(std::memory_order_acquire) == 0 &&
		                       inst.applied_map != tone_map.load();
		if (inst.sched_seq < state_log.Seq() || map_stale) { cand = i; break; }
#else
		if (inst.sleep_seq < state_log.Seq()) { cand = i; break; }
#endif
	}
	if (cand < 0) return;

	std::unique_lock lk(warmer_mutex, std::try_to_lock);
	if (!lk.owns_lock()) return;
#ifndef NUKED_SC55_ENGINE_88PRO
	if (!warmer_jobs.empty()) return;
#endif
	WarmJob& job = warmer_jobs.emplace_back();
	job.instance   = cand;
	job.target_seq = state_log.Seq();
#ifdef NUKED_SC55_ENGINE_88PRO
	state_log.CopySince(instances[cand].sched_seq, job.entries);
	instances[cand].sched_seq = job.target_seq;
#else
	state_log.CopySince(instances[cand].sleep_seq, job.entries);
#endif
	instances[cand].warming->fetch_add(1, std::memory_order_release);
	lk.unlock();
	warmer_cv.notify_one();
}

//----------------------------------------------------------------------------
// Dynamic instance management
//----------------------------------------------------------------------------
void NukedSc55::ManageInstances(const int incoming_note_ons)
{
	const int cap    = partials_per_instance;
	const int margin = 2;

	int free = 0;
	for (int i = 0; i < NumInstances(); ++i) {
		if (instances[i].awake) {
			free += cap - router.MeasuredLoad(i);
		}
	}
	int awake_count = 0;
	for (const auto& inst : instances) awake_count += inst.awake;
	// Keep ~4 free partials per awake instance, so re-triggers of held keys
	// can stay on their instance and the firmware decides about them exactly
	// like on the hardware.
	// Waking happens synchronously before this block's notes are routed,
	// so only the notes of this block plus a small margin must fit.
	(void)awake_count;
	const int need = incoming_note_ons * 2 + margin;

	// Waking now happens on demand in the router, note by note.

	// Put at most one idle instance (highest index first) to sleep once it
	// has been silent for a while (incl. reverb tail) and the remaining
	// awake ones keep a quarter unit of headroom. Waking is cheap thanks to
	// the background warmer, so no large hysteresis is needed. Key ownership
	// does not block sleeping: the instance is verifiably silent. Its held
	// keys stay with it and are settled when it wakes (ReleaseMissedKeys).
	for (int i = NumInstances() - 1; i >= min_active; --i) {
		auto& inst = instances[i];
		if (!inst.awake) continue;
		const bool above_limit = i >= router.Allowed();
		// Output below -80 dBFS for the whole period: anything still left
		// on this instance (e.g. an endless quiet release) is inaudible.
		if (inst.silent_frames >= sleep_after_frames &&
		    (above_limit || free - cap + router.MeasuredLoad(i) >= need + cap / 4)) {
			Sleep(i);
			break;
		}
	}
}

void NukedSc55::Sleep(const int i)
{
	auto& inst     = instances[i];
	inst.awake     = false;
	router.HeldKeys(i, inst.keys_at_sleep);
	inst.sleep_seq = state_log.Seq();
	inst.sched_seq = inst.sleep_seq;
	inst.queue.clear(); // (bytes still waiting for its MIDI buffer stay: they are state, fed on waking)
	inst.buf_l.clear();
	inst.buf_r.clear();
	inst.read_pos      = 0;
	inst.silent_frames = 0;
	router.SetAwake(i, false);
	++sleeps;
	log("Poly: instance %d -> sleep", i);
}

// A unit may fall asleep while keys are still down on it, e.g. when a part
// is faded out with CC7 = 0 under held notes. Their note-offs (or All Notes
// Off) then reach only the awake units; without this the sleeping unit kept
// the voices and they came back as hanging notes once it woke and the part
// was turned up again (issue #92). Before its state is replayed, the unit
// gets a note-off for every key released while it slept, and All Sound Off
// on channels where it holds no key any more, so released voices are gone
// at once instead of fading out audibly after the replay. Keys the host
// still holds stay down, as on the hardware.
// Returns the bytes to send, per input port.
std::array<std::vector<uint8_t>, NukedSc55::kMaxPorts> NukedSc55::ReleaseMissedKeys(const int i)
{
	std::array<std::vector<uint8_t>, kMaxPorts> out;
	auto& keys = instances[i].keys_at_sleep;
	int last_lch = -1;
	for (const auto key : keys) {
		const int lch = key / 128, note = key % 128;
		const int port = lch / 16;
		if (port >= NumPorts() || router.OwnsKey(i, lch, note)) continue;
		const auto ch = static_cast<uint8_t>(lch % 16);
		out[port].insert(out[port].end(), {uint8_t(0x80 | ch), uint8_t(note), 0});
#ifdef NUKED_SC55_ENGINE_88PRO
		const bool la = IsLa(); // (the LA firmware ignores All Sound Off)
#else
		const bool la = false;
#endif
		if (!la && lch != last_lch && !router.OwnsKeysOn(i, lch)) {
			out[port].insert(out[port].end(), {uint8_t(0xb0 | ch), 120, 0});
		}
		last_lch = lch;
	}
	keys.clear();
	return out;
}

void NukedSc55::Wake(const int i)
{
	const auto wake_t0 = std::chrono::steady_clock::now();
	int replayed_bytes = 0;
	auto& inst = instances[i];
#ifdef NUKED_SC55_ENGINE_88PRO
	while (!inst.booted->load(std::memory_order_acquire)) { // still booting in the background
		std::this_thread::sleep_for(std::chrono::microseconds(500));
	}
	while (inst.warming->load(std::memory_order_acquire) != 0) {
		std::this_thread::yield();
	}
	inst.buf_l.clear();
	inst.buf_r.clear();
	{
		size_t bytes = 0;
		const auto released = ReleaseMissedKeys(i);
		for (int port = 0; port < NumPorts(); ++port) {
			if (released[port].empty()) continue;
			emu88_parse_stream_on_port(inst.ctx, port, released[port].data(),
			                           static_cast<uint32_t>(released[port].size()));
			bytes += released[port].size();
			replayed_bytes += static_cast<int>(released[port].size());
		}
		state_log.ForEachSince(inst.sleep_seq, [&](const StateLog::Entry& e) {
			if ((Is88() || Is88Pro()) && StateLog::IsCm64Marker(e.bytes)) {
				E88Drain(inst, bytes, 0.005);
				bytes = 0;
				E88Cm64Sync(inst);
				return;
			}
			emu88_parse_stream_on_port(inst.ctx, e.port, e.bytes.data(), static_cast<uint32_t>(e.bytes.size()));
			bytes += e.bytes.size();
			replayed_bytes += static_cast<int>(e.bytes.size());
			if (e.is_reset) {
				E88Drain(inst, bytes, ResetSettleSeconds(e));
				bytes = 0;
			}
		});
		E88Drain(inst, bytes, 0.005);
	}
	// Map not yet on this unit (warmer did not get to it): switch it while
	// it plays instead of blocking the audio thread.
	E88StartMapSequence(inst, tone_map.load()); // no-op if already on the map
	if (Is55E()) {
		E55ApplyMutes(inst, applied_mute55); // panel MUTE flags are not part of the state log
		E55ApplyRxSwitches(inst);            // nor the system menu's Rx switches
	}
#else
	const auto step_until_drained = [&](double extra_seconds) {
		DrainUnit(inst);
		const auto extra = static_cast<size_t>(render_sample_rate_hz * extra_seconds);
		const auto target = inst.buf_l.size() + extra;
		while (inst.buf_l.size() < target) {
			StepUnit(inst);
		}
		inst.buf_l.clear();
		inst.buf_r.clear();
	};

	// A background sync may be running on this instance: let it finish.
	while (inst.warming->load(std::memory_order_acquire) != 0) {
		std::this_thread::yield();
	}
	inst.buf_l.clear();
	inst.buf_r.clear();

	const auto released = ReleaseMissedKeys(i);
	PostToUnit(inst, std::span{released[0].data(), released[0].size()});
	replayed_bytes += static_cast<int>(released[0].size());

	// Replay what the instance missed since its last sync (compacted).
	state_log.ForEachSince(inst.sleep_seq, [&](const StateLog::Entry& e) {
		PostToUnit(inst, std::span{e.bytes.data(), e.bytes.size()});
		replayed_bytes += static_cast<int>(e.bytes.size());
		if (e.is_reset) {
			step_until_drained(0.06); // firmware needs time after GS reset
		}
	});
	step_until_drained(0.005);
	E55ApplyMutes(inst, applied_mute55); // panel MUTE flags are not part of the state log
	E55ApplyRxSwitches(inst);            // nor the system menu's Rx switches
#endif

	inst.read_pos      = 0;
	inst.silent_frames = 0;
	inst.awake         = true;
	router.SetAwake(i, true);
	router.SetMeasuredLoad(i, ActivePartials(i));
	++wakes;
	inst.last_wake_ms = std::chrono::duration<double, std::milli>(
	        std::chrono::steady_clock::now() - wake_t0).count();
	inst.last_wake_bytes = replayed_bytes;
	log("Poly: instance %d -> awake", i);
}

//----------------------------------------------------------------------------
// WorkerPool
//----------------------------------------------------------------------------
void WorkerPool::Start(const int num_threads)
{
	Stop();
	quit = false;
	for (int i = 0; i < num_threads; ++i) {
		threads.emplace_back([this] { WorkerLoop(); });
	}
}

void WorkerPool::Stop()
{
	{
		std::lock_guard lk(m);
		quit = true;
	}
	cv_start.notify_all();
	for (auto& t : threads) {
		t.join();
	}
	threads.clear();
}

void WorkerPool::Drain()
{
	for (int i = next.fetch_add(1); i < job_count; i = next.fetch_add(1)) {
		(*job)(i);
	}
}

// The audio thread waits for the workers at the end of every block, so a worker must not be preempted by
// other programs' threads: with normal priority one could lose a scheduler time slice while the audio
// thread (high priority in a host) waits for it, and the block missed its deadline (measured under CPU
// load with tools/polybench: SC-55, SC-88 Pro, SC-8850). On Windows the workers therefore join the
// "Pro Audio" MMCSS class like a host's audio thread, or run at THREAD_PRIORITY_HIGHEST where MMCSS is
// not available. They only run while units render; between blocks they wait.
namespace {
class WorkerPriority {
public:
	WorkerPriority()
	{
#ifdef _WIN32
		if (HMODULE av = LoadLibraryA("avrt.dll")) {
			using SetFn = HANDLE(WINAPI*)(LPCWSTR, LPDWORD);
			const auto set = reinterpret_cast<SetFn>(reinterpret_cast<void*>(GetProcAddress(av, "AvSetMmThreadCharacteristicsW")));
			revert = reinterpret_cast<RevertFn>(reinterpret_cast<void*>(GetProcAddress(av, "AvRevertMmThreadCharacteristics")));
			DWORD task = 0;
			if (set) mmcss = set(L"Pro Audio", &task);
			if (mmcss) lib = av;
			else FreeLibrary(av);
		}
		if (!mmcss) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
#endif
	}
	~WorkerPriority()
	{
#ifdef _WIN32
		if (mmcss && revert) revert(mmcss);
		if (lib) FreeLibrary(lib);
#endif
	}
	WorkerPriority(const WorkerPriority&)            = delete;
	WorkerPriority& operator=(const WorkerPriority&) = delete;

private:
#ifdef _WIN32
	using RevertFn = BOOL(WINAPI*)(HANDLE);
	HANDLE mmcss    = nullptr;
	HMODULE lib     = nullptr;
	RevertFn revert = nullptr;
#endif
};
} // namespace

void WorkerPool::WorkerLoop()
{
	const WorkerPriority priority;
	uint64_t seen = 0;
	for (;;) {
		{
			std::unique_lock lk(m);
			cv_start.wait(lk, [&] { return quit || generation != seen; });
			if (quit) {
				return;
			}
			seen = generation;
		}
		Drain();
		{
			std::lock_guard lk(m);
			if (--busy == 0) {
				cv_done.notify_one();
			}
		}
	}
}

void WorkerPool::Run(const int count, const std::function<void(int)>& fn)
{
	if (threads.empty() || count <= 1) {
		for (int i = 0; i < count; ++i) {
			fn(i);
		}
		return;
	}
	{
		std::lock_guard lk(m);
		job       = &fn;
		job_count = count;
		next.store(0);
		busy = static_cast<int>(threads.size());
		++generation;
	}
	cv_start.notify_all();
	Drain(); // the audio thread works too
	std::unique_lock lk(m);
	cv_done.wait(lk, [&] { return busy == 0; });
	job = nullptr;
}

void NukedSc55::ResampleAndPublishFrames(const uint32_t num_out_frames,
                                         float* out_left, float* out_right)
{
	log("RenderAndPublishFrames: num_out_frames: %d", num_out_frames);

	// Speex returns the number of actually consumed and written samples in `in_len` and
	// `out_len`. Either the output is full (input may be left over for the next call) or all
	// input has been consumed (then more is rendered and resampled into the rest of the output).
	// Consumed input is removed after every pass, so leftovers are always kept; should the output
	// still not be full after the second pass, the rest is silence rather than whatever the host
	// buffer held (issue #63).
	uint32_t written = 0;
	for (int pass = 0; pass < 2 && written < num_out_frames; ++pass) {
		if (pass > 0) {
			// "It's the only way to be sure"
			const auto more = static_cast<uint32_t>(std::ceil(
			        static_cast<double>(num_out_frames - written) * resample_ratio));
			RenderAudio(more);
		}
		const auto input_len = static_cast<spx_uint32_t>(render_buf[0].size());
		log("  input_len: %d", input_len);

		spx_uint32_t in_len  = input_len;
		spx_uint32_t out_len = num_out_frames - written;
		speex_resampler_process_float(
		        resampler, 0, render_buf[0].data(), &in_len, out_left + written, &out_len);

		in_len  = input_len;
		out_len = num_out_frames - written;
		speex_resampler_process_float(
		        resampler, 1, render_buf[1].data(), &in_len, out_right + written, &out_len);

		if (in_len >= input_len) {
			render_buf[0].clear();
			render_buf[1].clear();
		} else if (in_len > 0) {
			render_buf[0].erase(render_buf[0].begin(), render_buf[0].begin() + in_len);
			render_buf[1].erase(render_buf[1].begin(), render_buf[1].begin() + in_len);
		}
		written += out_len;
	}
	for (uint32_t i = written; i < num_out_frames; ++i) {
		out_left[i]  = 0.0f;
		out_right[i] = 0.0f;
	}
}

// ---- Display SysEx pacing (all models, issue #42) ----

bool NukedSc55::IsDisplaySysEx(const std::span<const uint8_t> msg)
{
	return msg.size() >= 10 && msg.size() <= kDispBytes && msg[0] == 0xf0 && msg[1] == 0x41 &&
	       msg[3] == 0x45 && msg[4] == 0x12 && msg.back() == 0xf7;
}

void NukedSc55::DispQueue(const std::span<const uint8_t> msg, const uint8_t port)
{
	// newest data for the same address replaces a message still waiting
	for (auto& d : disp_pending) {
		if (d.port == port && d.size == msg.size() && d.bytes[5] == msg[5] && d.bytes[6] == msg[6] &&
		    d.bytes[7] == msg[7]) {
			std::copy(msg.begin(), msg.end(), d.bytes.begin());
			return;
		}
	}
	if (disp_pending.size() >= kDispMax) disp_pending.erase(disp_pending.begin());
	DispMsg d;
	d.port = port;
	d.size = static_cast<uint16_t>(msg.size());
	std::copy(msg.begin(), msg.end(), d.bytes.begin());
	disp_pending.push_back(d);
}

#ifdef NUKED_SC55_ENGINE_88PRO
void NukedSc55::WireDecay() const
{
	if (render_frame_count > wire_frame) {
		wire_bytes = std::max(0.0, wire_bytes - kWireRate8820 * static_cast<double>(render_frame_count - wire_frame) / render_sample_rate_hz);
		wire_frame = render_frame_count;
	}
}
#endif

size_t NukedSc55::MidiBacklog(const int i) const
{
	const auto& inst = instances[i];
	if (!inst.awake) return 0;
#ifdef NUKED_SC55_ENGINE_88PRO
	if (!inst.ctx) return 0;
	size_t n = emu88_get_midi_in_backlog(inst.ctx);
	if (Is8820() && i == 0) {
		WireDecay();
		n = std::max(n, static_cast<size_t>(wire_bytes));
	}
#else
	const auto& mcu = inst.emu->GetMCU();
	size_t n = (mcu.uart_write_ptr + uart_buffer_size - mcu.uart_read_ptr) % uart_buffer_size;
	n += inst.uart_wait.size() - inst.uart_wait_pos;
#endif
	for (const auto& ev : inst.queue) n += ev.size;
	return n;
}

bool NukedSc55::DispReady() const
{
	if (!disp_pending.empty() || instances.empty() || !instances[0].awake) return false;
#ifdef NUKED_SC55_ENGINE_88PRO
	if (!instances[0].booted->load(std::memory_order_acquire)) return false;
#endif
	return MidiBacklog(0) < kDispBacklog;
}

void NukedSc55::DispFeed()
{
	if (disp_pending.empty() || instances.empty() || !instances[0].awake) return;
#ifdef NUKED_SC55_ENGINE_88PRO
	if (!instances[0].booted->load(std::memory_order_acquire)) return;
#endif
	size_t backlog = MidiBacklog(0);
	size_t n = 0;
	while (n < disp_pending.size() && backlog < kDispBacklog) {
		const auto& d = disp_pending[n++];
		QueueMidi(PolyRouter::Mask{1}, d.bytes.data(), d.size, 0, d.port);
		backlog += d.size;
	}
	disp_pending.erase(disp_pending.begin(), disp_pending.begin() + static_cast<std::ptrdiff_t>(n));
}

#ifdef NUKED_SC55_ENGINE_88PRO
// ---- SC-8820 front panel: INST MAP and VOLUME push (PREVIEW) of unit 0 -------------------------
// The GUI's switches go to unit 0 as on the hardware. When unit 0 shows the map (after a press),
// that map becomes the plugin's tone map; the other units follow with their own presses.
void NukedSc55::E8820PanelInput()
{
	auto& inst = instances[0];
	if (!inst.ctx) return;
	if (inst.seq_len > 0) { // a map sequence of the plugin has the switches
		applied_buttons = ~0u;
		return;
	}
	ui_leds8820.store(inst.leds_shown, std::memory_order_relaxed);
	const uint32_t buttons = ui_panel_buttons.load(std::memory_order_relaxed) & 3u;
	if (buttons != applied_buttons) {
		emu88_set_panel_buttons(inst.ctx, buttons);
		applied_buttons = buttons;
	}
	// Only a press in the GUI chooses the map; maps that unit 0 shows while the plugin itself
	// steps it towards the tone map are intermediate states.
	if (buttons & kBtn8820InstMap)
		gui_map_until = render_frame_count + static_cast<uint64_t>(render_sample_rate_hz * 1.5);
	if (render_frame_count > gui_map_until) return;
	const int shown = E8820ShownMap(inst.leds_shown);
	if (shown < 0) return;
	inst.applied_map = shown;
	if (shown != tone_map.load()) tone_map.store(shown);
}
#endif

#ifdef NUKED_SC55_ENGINE_88PRO
// ---- SC-8820, Pro interface: part display (issue #49) ------------------------------------------------
// The SC-8820 has no display, but its firmware keeps every part's parameters and the name of the
// tone it plays in work RAM (found by comparing RAM dumps before and after Program Change, Bank
// Select, CC 7/10/91/93, GS "Use for Rhythm Part"): one 0x450-byte record per part, per port in
// GS block order (part 10, parts 1-9, parts 11-16), and the drum-set names of the two rhythm maps
// per port in records of 0x50c bytes. All units hold the same state, unit 0 is read.
namespace {
constexpr uint32_t kRam8820Part = 0x010448e4, kRam8820PartSize = 0x450;
constexpr uint32_t kRam8820DrumName = 0x0104dca0, kRam8820DrumSize = 0x50c;
// offsets in a part record
constexpr uint32_t kP20Msb = 0x00, kP20Prog = 0x01, kP20Index = 0x04, kP20Flags = 0x05, kP20Vol = 0x08,
                   kP20Pan = 0x09, kP20Cho = 0x0e, kP20Rev = 0x0f, kP20Lsb = 0x70, kP20Name = 0xa8;
constexpr uint8_t kP20Rhythm = 0x10, kP20RhythmMap2 = 0x40; // flags: rhythm part, rhythm map 2 (else 1)
} // namespace

// SC-D70 panel: GS / GM lamps follow GM On, GM2 On and GM Off (universal non-realtime 7E xx 09 01 / 03 / 02)
// and GS Reset or System Mode Set (Roland DT1 40 00 7F / 00 00 7F)
void NukedSc55::TrackGsGm(std::span<const uint8_t> m)
{
	if (m.size() >= 6 && m[1] == 0x7e && m[3] == 0x09) {
		if (m[4] == 0x01 || m[4] == 0x03) ui_gm_mode = 1;
		else if (m[4] == 0x02) ui_gm_mode = 0;
	} else if (m.size() >= 10 && m[1] == 0x41 && m[3] == 0x42 && m[4] == 0x12 && m[6] == 0x00 && m[7] == 0x7f &&
	           (m[5] == 0x40 || m[5] == 0x00)) {
		ui_gm_mode = 0;
	}
}

void NukedSc55::E8820ReadParts()
{
	auto& inst = instances[0];
	if (!inst.ctx || !inst.booted->load()) return;
	const auto every = static_cast<uint64_t>(render_sample_rate_hz / 30.0); // ~30 times a second
	if (render_frame_count < parts_read_at + every && parts_read_at != 0) return;
	parts_read_at = std::max<uint64_t>(render_frame_count, 1);
	std::array<PartInfo8820, 32> info{};
	for (int part = 0; part < 32; ++part) {
		const int ch    = part % 16;
		const int block = ch == 9 ? 0 : (ch < 9 ? ch + 1 : ch); // GS part block: 0 = part 10
		const uint32_t rec = kRam8820Part + static_cast<uint32_t>((part / 16) * 16 + block - 1) * kRam8820PartSize;
		uint8_t r[kP20Name + 12] = {};
		emu88_peek_work_ram(inst.ctx, rec, r, sizeof(r));
		auto& pi = info[part];
		pi.valid  = r[kP20Index] == part;
		pi.msb    = r[kP20Msb] & 0x7f;
		pi.prog   = r[kP20Prog] & 0x7f;
		pi.lsb    = r[kP20Lsb] & 0x7f;
		pi.vol    = r[kP20Vol] & 0x7f;
		pi.pan    = r[kP20Pan] & 0x7f;
		pi.rev    = r[kP20Rev] & 0x7f;
		pi.cho    = r[kP20Cho] & 0x7f;
		pi.rhythm = (r[kP20Flags] & kP20Rhythm) != 0;
		const uint8_t* name = r + kP20Name;
		uint8_t drum[12];
		if (pi.rhythm) {
			const int map = (part / 16) * 2 + ((r[kP20Flags] & kP20RhythmMap2) ? 1 : 0);
			emu88_peek_work_ram(inst.ctx, kRam8820DrumName + static_cast<uint32_t>(map) * kRam8820DrumSize, drum, 12);
			name = drum;
		}
		for (int i = 0; i < 12; ++i) pi.name[i] = (name[i] >= 0x20 && name[i] < 0x7f) ? static_cast<char>(name[i]) : ' ';
		int n = 12;
		while (n > 0 && pi.name[n - 1] == ' ') --n;
		pi.name[n] = 0;
	}
	if (part_info_mx.try_lock()) {
		part_info8820 = info;
		part_info_mx.unlock();
	} else {
		parts_read_at = 0; // GUI was reading: try again next block
	}
}

NukedSc55::PartInfo8820 NukedSc55::PartInfo(const int part)
{
	std::lock_guard lock(part_info_mx);
	return part_info8820[static_cast<size_t>(std::clamp(part, 0, 31))];
}

void NukedSc55::UiSendShort(const uint8_t s, const uint8_t d1, const uint8_t d2, const int port)
{
	const uint32_t w = ui_midi_w.load(std::memory_order_relaxed);
	if (w - ui_midi_r.load(std::memory_order_acquire) >= ui_midi.size()) return; // full: dropped
	ui_midi[w % ui_midi.size()].store(static_cast<uint32_t>(port & 0xff) << 24 | uint32_t{d2} << 16 |
	                                  uint32_t{d1} << 8 | s, std::memory_order_relaxed);
	ui_midi_w.store(w + 1, std::memory_order_release);
}

void NukedSc55::E8820SendUiMidi()
{
	uint32_t r       = ui_midi_r.load(std::memory_order_relaxed);
	const uint32_t w = ui_midi_w.load(std::memory_order_acquire);
	for (; r != w; ++r) {
		const uint32_t m = ui_midi[r % ui_midi.size()].load(std::memory_order_relaxed);
		InjectShort(static_cast<uint8_t>(m), static_cast<uint8_t>(m >> 8), static_cast<uint8_t>(m >> 16),
		            static_cast<uint16_t>(m >> 24));
	}
	ui_midi_r.store(r, std::memory_order_release);
}
#endif

#ifdef NUKED_SC55_ENGINE_88PRO
// Map shown by the PART B indicator (lamps ORed over a window), -1 if none is shown.
int NukedSc55::E8820ShownMap(const uint32_t leds)
{
	if ((leds & kLed8820MapShown) == 0) return -1;
	switch ((leds >> 4) & 0xfu) {
	case 0x1: return 0; // 55
	case 0x2: return 1; // 88
	case 0x4: return 2; // 88Pro
	case 0x8: return 3; // 8820
	default: return -1;
	}
}
#endif

#ifdef NUKED_SC55_ENGINE_88PRO
//----------------------------------------------------------------------------
// MT-32 / CM-32L (issue #69)
//----------------------------------------------------------------------------
bool NukedSc55::LaAvailable(const int d) const
{
	return d >= 0 && d < kLaDevices && la_have[d];
}

const char* NukedSc55::LaVersion(const int d) const
{
	return LaAvailable(d) ? la_version[d] : "";
}

// SETUP menu "Device": the units are created again as the chosen device, like swapping the module
// (what the host sent before is gone; hosts and games send their setup at the start of a song).
// Audio thread; Activate() boots the units in parallel.
void NukedSc55::LaSwitchDevice()
{
	if (last_sample_rate <= 0.0) return; // not activated yet: Activate() takes the chosen device
	log("MT-32: device %d -> %d", la_active.load(), la_device.load());
	Activate(last_sample_rate, 1, last_max_frames);
}

#ifdef NUKED_SC55_EMBED_ROMS
// Multi plug-in: every model family has one ROM set at a location of its own (p256_builder.multi_blob):
// "NKMS1" header, the emu88 device id, the number of images, then (location, offset, size) per image.
// The MT-32 / CM-32L sets stay at locations 0..2 (la_blob), as in the MT-32 plug-in.
namespace {
constexpr size_t kMultiLocSc55 = 0x10, kMultiLocSc88 = 0x11, kMultiLocSc88xx = 0x12;
struct MultiSet {
	int device = -1;
	const uint8_t* rp[5] = {};
	size_t rn[5]         = {};
};
[[maybe_unused]] bool FindMultiSet(const size_t location, MultiSet& out)
{
	for (int k = 0; k < g_embedded_rom_count; ++k) {
		const auto& r = g_embedded_roms[k];
		const size_t n = static_cast<size_t>(r.end - r.begin);
		if (r.location != location || n < 16 || std::memcmp(r.begin, "NKMS1\0\0\0", 8) != 0) continue;
		uint32_t dev = 0, count = 0;
		std::memcpy(&dev, r.begin + 8, 4);
		std::memcpy(&count, r.begin + 12, 4);
		if (count > 5 || 16 + 16ull * count > n) return false;
		out = {};
		out.device = static_cast<int>(dev);
		for (uint32_t i = 0; i < count; ++i) {
			uint32_t e[4];
			std::memcpy(e, r.begin + 16 + 16 * i, sizeof(e));
			if (e[0] >= 5 || static_cast<uint64_t>(e[1]) + e[2] > n) return false;
			out.rp[e[0]] = r.begin + e[1];
			out.rn[e[0]] = e[2];
		}
		return true;
	}
	return false;
}
} // namespace

void NukedSc55::EmbeddedImages(const uint8_t* rp[5], size_t rn[5]) const
{
#ifdef NUKED_SC55_MULTI
	MultiSet set;
	const size_t loc = Is55E() ? kMultiLocSc55 : (Is88Pro() || Is88()) ? kMultiLocSc88 : kMultiLocSc88xx;
	if (FindMultiSet(loc, set))
		for (int i = 0; i < 5; ++i) rp[i] = set.rp[i], rn[i] = set.rn[i];
#else
	for (int k = 0; k < g_embedded_rom_count; ++k) {
		const auto& r = g_embedded_roms[k];
		if (r.location < 5) {
			rp[r.location] = r.begin;
			rn[r.location] = static_cast<size_t>(r.end - r.begin);
		}
	}
#endif
}
#endif

#ifdef NUKED_SC55_MULTI
const char* NukedSc55::EntryKey(const int entry)
{
	static const char* const keys[kNumEntries] = {"mt32_1", "mt32_2", "cm32l", "sc55", "sc88", "sc88xx"};
	return entry >= 0 && entry < kNumEntries ? keys[entry] : "";
}

const char* NukedSc55::EntryName(const int entry) const
{
	switch (entry) {
	case kMt32Old: return "MT-32 (1.x)";
	case kMt32New: return "MT-32 (2.x)";
	case kCm32l: return entry_cm64 ? "CM-64" : "CM-32L"; // the CM-64 replaces the CM-32L when both of its sets are there (issue #150)
	case kSc55: return entry_mk2 ? "SC-55mkII" : "SC-55";
	case kSc88: return entry_model[kSc88] == Model::Sc88 ? "SC-88" : "SC-88 Pro";
	case kSc88xx: return entry_model[kSc88xx] == Model::Sc8820 ? "SC-8820" : "SC-8850";
	default: return "";
	}
}

const char* NukedSc55::EntryVersion(const int entry) const
{
	if (entry >= kMt32Old && entry <= kCm32l) return la_version[entry]; // (the CM-64 has the version of the CM-32L set)
	if (entry == kSc55) return entry_mk2 ? "1.01" : "1.21";
	return "";
}

void NukedSc55::RequestEntry(const int entry)
{
	if (EntryAvailable(entry)) entry_request = entry;
}

// Which entries have ROMs, and which device runs each: SC-88 Pro before SC-88, SC-8850 before SC-8820, SC-55 v1.21
// before the mkII, as decided for issue #142 (the builder embeds only the preferred set of each family).
void NukedSc55::ScanEntries()
{
	for (auto& h : entry_have) h = false;
	entry_cm64 = false;
	entry_model[kMt32Old] = entry_model[kMt32New] = entry_model[kCm32l] = Model::Mt32;
	entry_model[kSc55]   = Model::Sc55E;
	entry_model[kSc88]   = Model::Sc88Pro;
	entry_model[kSc88xx] = Model::Sc8850;
#ifdef NUKED_SC55_EMBED_ROMS
	for (int k = 0; k < g_embedded_rom_count; ++k) {
		const auto& r = g_embedded_roms[k];
		const size_t n = static_cast<size_t>(r.end - r.begin);
		if (r.location < kLaCm64 && n >= 40 && std::memcmp(r.begin, "NKLA1\0\0\0", 8) == 0) {
			entry_have[r.location] = true;
			std::memcpy(la_version[r.location], r.begin + 8, 15);
		}
		if (r.location == kLaCm64 && n >= 40 && std::memcmp(r.begin, "NKP32\0\0\0", 8) == 0) entry_cm64 = true; // the CM-32P set
	}
	entry_cm64 = entry_cm64 && entry_have[kCm32l]; // CM-64 = CM-32L + CM-32P: the family entry runs it when both are there
	MultiSet set;
	if (FindMultiSet(kMultiLocSc55, set)) {
		entry_have[kSc55] = true;
		entry_mk2         = set.rn[1] == 0x80000;
	}
	if (FindMultiSet(kMultiLocSc88, set)) {
		entry_have[kSc88]  = true;
		entry_model[kSc88] = set.device == EMU88_DEVICE_SC88 ? Model::Sc88 : Model::Sc88Pro;
	}
	if (FindMultiSet(kMultiLocSc88xx, set)) {
		entry_have[kSc88xx]  = true;
		entry_model[kSc88xx] = set.device == EMU88_DEVICE_SC8820 ? Model::Sc8820 : Model::Sc8850;
	}
#else
	// ROM files (development builds): all folders once, then what 88emu found
	for (const auto& base : GetRomBasePaths()) {
		for (const char* sub : {"SC-88Pro", "SC-8850", "SC-88", "SC-8820", "MT-32", "CM-32P", "CM-64", "SC-55-v1.21", "SC-55mk2-v1.01"})
			emu88_add_rom_path((base / sub).string().c_str());
		emu88_add_rom_path(base.string().c_str());
	}
	for (int d = 0; d < kLaCm64; ++d) {
		entry_have[d] = emu88_is_device_available(kLaDeviceIds[d]) != 0;
		la_version[d][0] = 0; // (the firmware version is known for embedded sets only)
	}
	entry_cm64 = emu88_is_device_available(EMU88_DEVICE_CM64) != 0;
	entry_mk2         = !emu88_is_device_available(EMU88_DEVICE_SC55) && emu88_is_device_available(EMU88_DEVICE_SC55MK2);
	entry_have[kSc55] = emu88_is_device_available(EMU88_DEVICE_SC55) || entry_mk2;
	if (emu88_is_device_available(EMU88_DEVICE_SC88PRO)) entry_have[kSc88] = true;
	else if (emu88_is_device_available(EMU88_DEVICE_SC88)) entry_have[kSc88] = true, entry_model[kSc88] = Model::Sc88;
	if (emu88_is_device_available(EMU88_DEVICE_SC8850)) entry_have[kSc88xx] = true;
	else if (emu88_is_device_available(EMU88_DEVICE_SC8820)) entry_have[kSc88xx] = true, entry_model[kSc88xx] = Model::Sc8820;
#endif
	for (int e = 0; e < kNumEntries; ++e) log("Multi: %s %s", EntryKey(e), entry_have[e] ? EntryName(e) : "-");
}

// Model, device and the settings a device starts with (the units are stopped)
void NukedSc55::SetEntry(const int entry)
{
	model = entry_model[entry];
	dev   = DevOfModel(model);
	if (entry <= kCm32l) {
		la_device = entry == kCm32l && entry_cm64 ? kLaCm64 : entry; // the CM-64 takes the CM-32L's place when its ROMs are there
		partials_per_instance = LaPartialsFor(la_device.load());
	}
	la_active     = -1;
	tone_map      = DefaultToneMap();
	last_tone_map = DefaultToneMap();
	ui_map_mixed  = false;
	ui_map_shown  = DefaultToneMap();
	map_reapply   = false;
	gain_db       = 0.0f;
	system_mode   = 0;
	preview_note  = 60;
	ui_style      = 1; // SC-8820: its own panel only (no SC-D70 in the multi plug-in)
	mute_mask     = 0;
	applied_mutes = 0;
	ui_panel_buttons = 0;
	ui_encoder       = 0;
	applied_buttons  = 0;
	selected_port    = 0;
	entry_active     = entry;
}

// "Model" list, state or INI: the units are created again as the new model, like swapping the module (what the host
// sent before is gone). Each model keeps its own settings (voices, GAIN, tone map, ...) while another one runs.
// Audio thread; a model whose units cannot be created leaves the plug-in on the previous one.
void NukedSc55::SwitchEntry()
{
	std::lock_guard lock(entry_mx); // StateString() / ParseState() on the main thread wait for the switch
	const int from = entry_active.load(), to = entry_request.load();
	if (!EntryAvailable(to)) {
		entry_request = from;
		return;
	}
	log("Multi: model %s -> %s", EntryKey(from), EntryKey(to));
	if (from >= 0 && !entry_keep_saved) {
		char buf[256];
		if (ModelStateString(buf, sizeof(buf)) > 0) entry_state[from] = buf;
	}
	entry_keep_saved = false;
	// The MIDI state the host has sent (the state log of the old model) goes to the new one, which boots from
	// power-on: without it the parts keep the default sounds until the player sends its setup again. Only on the
	// switch thread: Process() queues it when the units are there (an Activate() by the host starts over anyway).
	switch_carry.clear();
	if (tl_switch_worker && from >= 0 && from != to) state_log.CopySince(0, switch_carry);
	StopUnits();
	SetEntry(to);
	bool ok = InitModel();
	if (ok && !entry_state[to].empty()) ModelParseState(entry_state[to].c_str());
	else if (ok) ApplyIni(to); // never saved: the INI values (if any), else the defaults
	if (ok && last_sample_rate > 0.0) ok = Activate(last_sample_rate, 1, last_max_frames);
	if (!ok && from >= 0 && from != to) { // back to the model that ran
		log("Multi: %s failed, back to %s", EntryKey(to), EntryKey(from));
		entry_request = from;
		StopUnits();
		SetEntry(from);
		if (InitModel()) {
			if (!entry_state[from].empty()) ModelParseState(entry_state[from].c_str());
			if (last_sample_rate > 0.0) Activate(last_sample_rate, 1, last_max_frames);
		}
	}
	TrimHeap(); // temporary copies of the new model's ROM sets and the old model's leftovers
	// (the host is told by the editor when the user chose the model: state.mark_dirty is a main-thread call)
}

// Plays the state log of the model that was switched away from into the new one: the entries are the last
// Program/Bank/CC/RPN/Pitch values per channel and the SysEx settings since the last reset (see StateLog), in the
// order they were sent. After a reset the firmware needs its settle time. Returns the frame after the last one.
uint64_t NukedSc55::QueueCarriedState()
{
	uint64_t frame = render_frame_count;
	const auto rate = render_sample_rate_hz > 0.0 ? render_sample_rate_hz : 44100.0;
	for (const auto& e : switch_carry) {
		if (e.bytes.empty() || StateLog::IsCm64Marker(e.bytes)) continue; // (a panel function of the SC-88 family)
		const auto& b = e.bytes;
		if (b[0] == 0xf0) {
			HeldEvent h{frame, {}, {}, b};
			h.midi.header.type       = CLAP_EVENT_MIDI_SYSEX; // marker, as in held_events
			h.sysex.header.size      = sizeof(h.sysex);
			h.sysex.header.space_id  = CLAP_CORE_EVENT_SPACE_ID;
			h.sysex.header.type      = CLAP_EVENT_MIDI_SYSEX;
			h.sysex.header.flags     = kCarryFlag;
			h.sysex.port_index       = e.port;
			h.sysex.size             = static_cast<uint32_t>(b.size());
			held_events.push_back(std::move(h));
			if (e.is_reset) {
				const bool mode_set = b.size() >= 10 && b[1] == 0x41 && b[5] == 0x00 && b[6] == 0x00 && b[7] == 0x7f;
				frame += static_cast<uint64_t>(rate * (mode_set ? 0.2 : 0.1));
			}
			continue;
		}
		// one entry holds up to three channel messages (bank select + program, RPN select + data)
		for (size_t i = 0; i < b.size();) {
			const size_t n = ((b[i] & 0xf0) == 0xc0 || (b[i] & 0xf0) == 0xd0) ? 2 : 3;
			if (i + n > b.size()) break;
			HeldEvent h{frame, {}, {}, {}};
			h.midi.header.size     = sizeof(h.midi);
			h.midi.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
			h.midi.header.type     = CLAP_EVENT_MIDI;
			h.midi.header.flags    = kCarryFlag;
			h.midi.port_index      = e.port;
			for (size_t k = 0; k < n; ++k) h.midi.data[k] = b[i + k];
			held_events.push_back(std::move(h));
			i += n;
		}
	}
	switch_carry.clear();
	return frame;
}

void NukedSc55::JoinSwitch()
{
	if (tl_switch_worker) return; // the switch thread's own Activate() / StopUnits() must not wait for itself
	if (switch_thread.joinable()) switch_thread.join();
}

// Process() while the new model boots: silence for the host, and the block's MIDI is kept (in order, limited: a
// flood of events or SysEx during a long switch drops the newest ones) to be played when the units are there.
void NukedSc55::StashSwitchEvents(const clap_process_t* process)
{
	constexpr size_t kMaxEvents = 8192, kMaxBytes = 1u << 20;
	if (process->audio_outputs_count >= 1) {
		auto& out = process->audio_outputs[0];
		for (uint32_t ch = 0; ch < out.channel_count; ++ch)
			if (out.data32 && out.data32[ch]) std::fill_n(out.data32[ch], process->frames_count, 0.0f);
	}
	const uint32_t n = process->in_events->size(process->in_events);
	for (uint32_t i = 0; i < n; ++i) {
		const auto event = process->in_events->get(process->in_events, i);
		if (event->space_id != CLAP_CORE_EVENT_SPACE_ID) continue;
		if (event->type != CLAP_EVENT_MIDI && event->type != CLAP_EVENT_MIDI_SYSEX) continue;
		if (switch_events.size() >= kMaxEvents) break;
		HeldEvent h{0, {}, {}, {}};
		if (event->type == CLAP_EVENT_MIDI_SYSEX) {
			h.sysex = *reinterpret_cast<const clap_event_midi_sysex_t*>(event);
			if (switch_event_bytes + h.sysex.size > kMaxBytes) continue;
			h.bytes.assign(h.sysex.buffer, h.sysex.buffer + h.sysex.size);
			h.midi.header.type = CLAP_EVENT_MIDI_SYSEX; // marker, as in held_events
			switch_event_bytes += h.sysex.size;
		} else {
			h.midi = *reinterpret_cast<const clap_event_midi_t*>(event);
		}
		switch_events.push_back(std::move(h));
	}
}
#endif

// The MT-32's switches and SELECT (the device's knob) on all units. The knob is a potentiometer
// (0..1023, starts at the top = "vol:100"); one SELECT detent moves it by kLaKnobStep.: they start identical and get
// the same messages, so the same presses keep their parameters identical.
void NukedSc55::LaPanelInput()
{
	const uint32_t buttons = ui_panel_buttons.load(std::memory_order_relaxed);
	const int detents      = ui_encoder.exchange(0);
	if (buttons == applied_buttons && detents == 0) return;
	for (auto& inst : instances) {
		if (!inst.ctx) continue;
		if (buttons != applied_buttons) emu88_set_panel_buttons(inst.ctx, buttons);
		if (detents != 0) emu88_turn_panel_encoder(inst.ctx, detents * kLaKnobStep);
	}
	applied_buttons = buttons;
}

bool NukedSc55::GetLaText(char* buf, const size_t size)
{
	std::unique_lock lock(units_mx, std::try_to_lock);
	if (!lock.owns_lock() || !lcd_ready.load() || instances.empty() || !instances[0].ctx || size == 0) return false;
	buf[0] = 0;
	emu88_get_display_text(instances[0].ctx, 0, buf, size);
	return true;
}

bool NukedSc55::GetLaDots(uint8_t* dots, const size_t size, const unsigned screen)
{
	std::unique_lock lock(units_mx, std::try_to_lock);
	if (!lock.owns_lock() || !lcd_ready.load() || instances.empty() || !instances[0].ctx) return false;
	// The LA board's display is one strip of 20 characters (120 x 9 dots); the CM-32P board's (the CM-64's screen 0) is
	// 16 characters over two lines (96 x 18 dots). Both come out with a row pitch of 120 dots: line n starts at row 9 * n.
	std::array<uint8_t, 120 * 18> raw{};
	int w = 0, h = 0, on = 0;
	if (!emu88_get_display_pixels(instances[0].ctx, screen, raw.data(), raw.size(), &w, &h, &on)) return false;
	if (!((w == 120 && h >= 8) || (w == 96 && h == 18)) || h > 18 || size < static_cast<size_t>(120) * h) return false;
	std::memset(dots, 0, size);
	if (!on) return true;
	for (int y = 0; y < h; ++y) std::memcpy(dots + static_cast<size_t>(y) * 120, raw.data() + static_cast<size_t>(y) * w, static_cast<size_t>(w));
	return true;
}
#endif

// --- <plug-in file name>.ini next to the plug-in (issues #142 and #155) ---

static std::string IniTrim(std::string s)
{
	const auto b = s.find_first_not_of(" \t\r");
	if (b == std::string::npos) return {};
	return s.substr(b, s.find_last_not_of(" \t\r") - b + 1);
}

// Name of a section or of "model=": the multi plug-in's model entries (the state keys, plus "cm64" for the cm32l entry,
// which runs as the CM-64 when the CM-32P set is there), the MT-32 plug-in's devices; the other plug-ins have none.
int NukedSc55::IniSection([[maybe_unused]] const std::string& name) const
{
#if defined(NUKED_SC55_MULTI)
	for (int e = 0; e < kNumEntries; ++e)
		if (name == EntryKey(e)) return e;
	return name == "cm64" ? static_cast<int>(kCm32l) : -1;
#elif defined(NUKED_SC55_DEVICE_LA)
	static_assert(kIniSections == kLaDevices);
	static const char* const keys[kIniSections] = {"mt32_1", "mt32_2", "cm32l", "cm64"};
	for (int d = 0; d < kIniSections; ++d)
		if (name == keys[d]) return d;
	return -1;
#else
	return -1;
#endif
}

// The plug-in file's name with .ini, next to the plug-in (read only, never written): "key = value" lines, ';' or '#'
// starts a comment. Keys: units (maximum number of active units), gain (dB, decimal point), map (tone map number as in
// the state; models with tone maps only). Plug-ins with several models or devices also take the start model (multi:
// "model") or start device (MT-32: "device"), general part only, and "[<name>]" sections whose values apply to that
// model or device only; values
// before any section apply to all. Unknown or invalid lines are logged and ignored.
void NukedSc55::ReadIni()
{
	ini_model = -1;
	ini_entry = {};
	std::filesystem::path file = path;
	file.replace_extension(".ini");
	std::ifstream in(file);
	if (!in) return;
	log("INI: reading %s", file.string().c_str());
	IniValues general;
	int section = -1; // -1: general part
	bool in_section = false;
	std::array<IniValues, kIniSections> own; // values written in a section of their own
	std::array<bool, kIniSections> own_units{}, own_map{}, own_gain{};
	std::string line;
	while (std::getline(in, line)) {
		if (const auto c = line.find_first_of(";#"); c != std::string::npos) line.resize(c);
		line = IniTrim(line);
		if (line.empty()) continue;
		if (line.front() == '[') {
			const auto close = line.find(']');
			std::string name = IniTrim(line.substr(1, close == std::string::npos ? std::string::npos : close - 1));
			for (auto& ch : name) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
			section    = IniSection(name);
			in_section = true;
			if (section < 0) log("INI: unknown section [%s]", name.c_str());
			continue;
		}
		const auto eq = line.find('=');
		if (eq == std::string::npos) { log("INI: ignored line \"%s\"", line.c_str()); continue; }
		std::string key = IniTrim(line.substr(0, eq)), val = IniTrim(line.substr(eq + 1));
		for (auto& ch : key) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
		for (auto& ch : val) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
		if (in_section && section < 0) continue; // unknown section: skip its lines
		IniValues& v = in_section ? own[section] : general;
		char* end = nullptr;
		if (key == (kMulti ? "model" : "device") && !in_section && kIniSections > 1) { // (MT-32 plug-in: "device")
			ini_model = IniSection(val);
			if (ini_model < 0) log("INI: unknown model \"%s\"", val.c_str());
		} else if (key == "units") {
			const long n = std::strtol(val.c_str(), &end, 10);
			if (end != val.c_str() && *end == 0 && n >= 1 && n <= 1000) { v.units = static_cast<int>(n); if (in_section) own_units[section] = true; }
			else log("INI: invalid units \"%s\"", val.c_str());
		} else if (key == "map") {
			const long n = std::strtol(val.c_str(), &end, 10);
			if (end != val.c_str() && *end == 0 && n >= 0 && n <= 9) { v.map = static_cast<int>(n); if (in_section) own_map[section] = true; }
			else log("INI: invalid map \"%s\"", val.c_str());
		} else if (key == "gain") {
			const double d = std::strtod(val.c_str(), &end);
			if (end != val.c_str() && *end == 0 && std::isfinite(d)) {
				v.gain     = std::clamp(static_cast<float>(d), kGainMinDb, kGainMaxDb);
				v.has_gain = true;
				if (in_section) own_gain[section] = true;
			} else log("INI: invalid gain \"%s\"", val.c_str());
		} else {
			log("INI: unknown key \"%s\"", key.c_str());
		}
	}
	for (int e = 0; e < kIniSections; ++e) { // own section over the general values
		ini_entry[e] = general;
		if (own_units[e]) ini_entry[e].units = own[e].units;
		if (own_map[e]) ini_entry[e].map = own[e].map;
		if (own_gain[e]) { ini_entry[e].gain = own[e].gain; ini_entry[e].has_gain = true; }
	}
}

// The running model takes the INI values of its section (after InitModel; a state loaded afterwards replaces them).
void NukedSc55::ApplyIni(const int section)
{
	if (section < 0 || section >= kIniSections) return;
	const IniValues& v = ini_entry[section];
	if (v.units > 0) SetMaxVoices(v.units * partials_per_instance); // units awake at most (clamped to the model's maximum)
#ifdef NUKED_SC55_ENGINE_88PRO
	if (v.map >= 0 && (HasToneMap() || Is8850() || Is88()) && v.map <= MaxToneMap()) tone_map = v.map;
#endif
	if (v.has_gain) gain_db = v.gain;
}
