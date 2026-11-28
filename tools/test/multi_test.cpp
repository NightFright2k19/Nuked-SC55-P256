// Issue #142, phase 3: the multi plug-in "Emu-SC Multi" (NUKED_SC55_MULTI). Switches through all model entries, checks
// the four note ports and the ports each model drops, F5 port select, per-model settings and the state round trip
// (also loaded before activation).
// Build: compile src/src/nuked_sc55.cpp and src/src/plugin.cpp with -DNUKED_SC55_ENGINE_88PRO -DNUKED_SC55_MULTI
// -DNUKED_SC55_POLY_TARGET_VOICES=256 (plus the backend objects and lib88emu, as for the other engine tests) and link
// them with this file. Run with SOUNDCANVAS_ROM_PATH set to a folder with the subfolders SC-88Pro, SC-8850, MT-32
// (the MT-32 old / new and CM-32L sets) and SC-55-v1.21.
#include "clap/clap.h"
#include "nuked_sc55.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>
#include <string>
#include <algorithm>
extern "C" const clap_plugin_entry_t clap_entry;
static std::vector<clap_event_midi_t> evs; static std::vector<const clap_event_header_t*> ptr;
static uint32_t sz(const clap_input_events_t*){return ptr.size();}
static const clap_event_header_t* gt(const clap_input_events_t*,uint32_t i){return ptr[i];}
static clap_host_t host{CLAP_VERSION_INIT,nullptr,"t","t","","1",[](const clap_host_t*,const char*)->const void*{return nullptr;},[](const clap_host_t*){},[](const clap_host_t*){},[](const clap_host_t*){}};
static const clap_plugin_factory_t* fa;
static int fails=0;
#define CHECK(c, ...) do{ bool ok_=(c); printf("%s ", ok_?"PASS":"FAIL"); printf(__VA_ARGS__); printf("\n"); if(!ok_) fails++; }while(0)
struct Inst {
  const clap_plugin_t* p; NukedSc55* ns; std::vector<float> L,R; float* ch[2]; clap_audio_buffer_t out{}; clap_input_events_t in{nullptr,sz,gt}; clap_process_t pr{};
  static constexpr uint32_t B=256;
  Inst(){ p=fa->create_plugin(fa,&host,"net.nuked_sc55_poly_clap.multi"); p->init(p); ns=(NukedSc55*)p->plugin_data; L.resize(B); R.resize(B); ch[0]=L.data(); ch[1]=R.data(); out.data32=ch; out.channel_count=2; pr.frames_count=B; pr.audio_outputs=&out; pr.audio_outputs_count=1; pr.in_events=&in; }
  void act(){ p->activate(p,48000,1,B); p->start_processing(p); }
  void midi(std::initializer_list<uint8_t> d, uint16_t port){ clap_event_midi_t m{}; m.header={sizeof(m),0,CLAP_CORE_EVENT_SPACE_ID,CLAP_EVENT_MIDI,0}; m.port_index=port; int i=0; for(auto b:d) m.data[i++]=b; evs.push_back(m); }
  double block(){ ptr.clear(); for(auto&e:evs) ptr.push_back(&e.header); auto st=p->process(p,&pr); evs.clear(); if(st==CLAP_PROCESS_ERROR) return -1; for(uint32_t i=0;i<B;i++){ acc+=L[i]; acc2+=L[i]*(double)L[i]; } return 0; }
  double acc=0, acc2=0;
  // standard deviation of the left channel (unit 0 keeps the emulator's idle DC offset)
  double run(double secs){ acc=acc2=0; int n=(int)(secs*48000/B); for(int i=0;i<n;i++){ if(block()<0) return -1; } double m=acc/(n*B); return sqrt(std::max(0.0, acc2/(n*B)-m*m)); }
  // a note on channel ch at a note port, rms while it sounds
  double note(uint16_t port, int ch=0){ run(2.0); midi({(uint8_t)(0x90|ch),60,110},port); double r=run(0.7); midi({(uint8_t)(0x80|ch),60,0},port); run(0.8); return r; }
  void sw(int e){ ns->RequestEntry(e); block(); }
  std::string state(){ char b[NukedSc55::kStateSize]; ns->StateString(b,sizeof b); return b; }
  ~Inst(){ p->stop_processing(p); p->deactivate(p); p->destroy(p); }
};
int main(){
  clap_entry.init("/tmp/x/p.clap"); fa=(const clap_plugin_factory_t*)clap_entry.get_factory(CLAP_PLUGIN_FACTORY_ID);
  CHECK(fa->get_plugin_count(fa)==1 && !strcmp(fa->get_plugin_descriptor(fa,0)->id,"net.nuked_sc55_poly_clap.multi"), "one descriptor: %s / %s", fa->get_plugin_descriptor(fa,0)->id, fa->get_plugin_descriptor(fa,0)->name);
  CHECK(fa->create_plugin(fa,&host,"net.nuked_sc55_poly_clap.sc88pro")==nullptr, "single IDs are not created");
  {
    Inst a; a.act();
    for(int e=0;e<NukedSc55::kNumEntries;e++) printf("  entry %s: %s %s %s\n", NukedSc55::EntryKey(e), a.ns->EntryAvailable(e)?"yes":"no", a.ns->EntryName(e), a.ns->EntryVersion(e));
    auto np=(const clap_plugin_note_ports_t*)a.p->get_extension(a.p,CLAP_EXT_NOTE_PORTS);
    CHECK(np->count(a.p,true)==4, "4 note ports");
    CHECK(a.ns->ActiveEntry()==NukedSc55::kSc88xx, "starts on the highest entry (%s)", a.ns->EntryName(a.ns->ActiveEntry()));
    for(int p=0;p<4;p++) CHECK(a.note(p)>0.002, "SC-8850 port %c audible", 'A'+p);
    a.ns->SetMaxVoices(192); 
    a.sw(NukedSc55::kSc88);
    CHECK(a.ns->ActiveEntry()==NukedSc55::kSc88 && a.ns->NumPorts()==2, "switched to %s", a.ns->EntryName(a.ns->ActiveEntry()));
    CHECK(a.note(0)>0.002 && a.note(1)>0.002, "SC-88 Pro ports A,B audible");
    CHECK(a.note(2)<2e-4 && a.note(3)<2e-4, "SC-88 Pro ports C,D dropped");
    a.midi({0xF5,2},0); CHECK(a.note(0)>0.002, "F5 02 -> IN B audible");
    a.midi({0xF5,3},0); CHECK(a.note(0)<2e-4, "F5 03 -> dropped");
    a.midi({0xF5,1},0); CHECK(a.note(0)>0.002, "F5 01 -> IN A again");
    a.ns->SetMaxVoices(128);
    a.sw(NukedSc55::kSc55);
    CHECK(a.ns->ActiveEntry()==NukedSc55::kSc55 && a.ns->NumPorts()==1, "switched to %s", a.ns->EntryName(a.ns->ActiveEntry()));
    CHECK(a.note(0)>0.002, "SC-55 port A audible");
    CHECK(a.note(1)<2e-4 && a.note(3)<2e-4, "SC-55 ports B,D dropped");
    for(int e: {NukedSc55::kCm32l, NukedSc55::kMt32Old, NukedSc55::kMt32New}){
      if(!a.ns->EntryAvailable(e)) { printf("  (no %s)\n", NukedSc55::EntryKey(e)); continue; }
      a.sw(e); CHECK(a.ns->ActiveEntry()==e, "switched to %s", a.ns->EntryName(e)); a.run(1.5);
      CHECK(a.note(0,1)>0.002, "%s channel 2 audible", a.ns->EntryName(e)); CHECK(a.note(1,1)<2e-4, "%s port B dropped", a.ns->EntryName(e)); }
    a.sw(NukedSc55::kSc88);
    CHECK(a.ns->max_voices.load()==128, "SC-88 Pro keeps its own voices (%d)", a.ns->max_voices.load());
    a.sw(NukedSc55::kSc88xx);
    CHECK(a.ns->max_voices.load()==192, "SC-8850 keeps its own voices (%d)", a.ns->max_voices.load());
    a.sw(NukedSc55::kSc55);
    std::string st=a.state(); printf("state:\n%s\n", st.c_str());
    CHECK(st.rfind("NSC55P2 model=sc55\n",0)==0, "state header");
    Inst b; CHECK(b.ns->ParseState(st.c_str()), "parse"); b.act();
    CHECK(b.ns->ActiveEntry()==NukedSc55::kSc55, "restored before activation: %s", b.ns->EntryName(b.ns->ActiveEntry()));
    CHECK(b.state()==st, "state round trip");
    CHECK(b.note(0)>0.002, "restored SC-55 audible");
    b.sw(NukedSc55::kSc88); CHECK(b.ns->max_voices.load()==128, "restored SC-88 Pro voices (%d)", b.ns->max_voices.load());
    std::string st2=b.state(); a.ns->ParseState(st2.c_str()); a.block();
    CHECK(a.ns->ActiveEntry()==NukedSc55::kSc88 && a.note(1)>0.002, "state load while active switches");
    CHECK(!a.ns->ParseState("NSC55P1 max_voices=64 gain=0"), "single-model state refused");
    a.ns->RequestEntry(NukedSc55::kSc88xx+1); a.block(); CHECK(a.ns->ActiveEntry()==NukedSc55::kSc88, "invalid entry ignored");
  }
  printf("%d failures\n", fails); return fails!=0;
}
