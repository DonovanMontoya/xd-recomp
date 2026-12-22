#pragma once
#include "version.hpp"
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>
#ifdef _WIN32
// The Windows C runtime names these differently; callers keep the POSIX names.
#include <process.h>
inline int setenv(const char* name,const char* value,int overwrite) {
  if(!overwrite && std::getenv(name))return 0;
  return _putenv_s(name,value);
}
#else
#include <unistd.h>
#endif
namespace xd {
namespace fs = std::filesystem;
inline std::string trim(std::string s) {
  auto a=s.find_first_not_of(" \t\r"), b=s.find_last_not_of(" \t\r");
  return a==std::string::npos ? "" : s.substr(a,b-a+1);
}
// Readers never see a partly written file.
inline void write_atomic(const fs::path& path,const std::string& text) {
  fs::create_directories(path.parent_path());
  auto temporary=path; temporary += ".tmp-"+std::to_string(getpid());
  std::ofstream f(temporary,std::ios::binary|std::ios::trunc);
  if(!f) throw std::runtime_error("Cannot write " + temporary.string());
  f<<text;f.close();
  if(!f) {fs::remove(temporary);throw std::runtime_error("Could not finish writing " + path.string());}
  fs::rename(temporary,path);
}
// Retain unknown keys, comments, and bare patch-name lines in Dolphin profiles.
class Ini {
  fs::path path;
  std::vector<std::string> lines;
public:
  explicit Ini(fs::path p):path(std::move(p)) {
    std::ifstream f(path); std::string line;
    if(!f && fs::exists(path)) throw std::runtime_error("Cannot read " + path.string());
    while(std::getline(f,line)) lines.push_back(line);
  }
  std::string get(const std::string& section,const std::string& key,std::string fallback) const {
    std::string current;
    for(const auto& line:lines) {
      auto s=trim(line);
      if(s.starts_with('[') && s.ends_with(']')) current=s.substr(1,s.size()-2);
      auto eq=s.find('=');
      if(current==section && eq!=std::string::npos && trim(s.substr(0,eq))==key)
        fallback=trim(s.substr(eq+1));
    }
    return fallback;
  }
  int number(const std::string& section,const std::string& key,int fallback,int lo,int hi) const {
    try {return std::clamp(std::stoi(get(section,key,std::to_string(fallback))),lo,hi);}
    catch(...) {return fallback;}
  }
  void set(const std::string& section,const std::string& key,const std::string& value) {
    std::string current; bool inserted=false;
    std::vector<std::string> out;
    for(const auto& line:lines) {
      auto s=trim(line);
      if(s.starts_with('[') && s.ends_with(']')) {
        if(current==section && !inserted) {out.push_back(key+" = "+value);inserted=true;}
        current=s.substr(1,s.size()-2);
      }
      auto eq=s.find('=');
      if(current==section && eq!=std::string::npos && trim(s.substr(0,eq))==key) {
        if(!inserted) {out.push_back(key+" = "+value);inserted=true;}
      } else out.push_back(line);
    }
    if(!inserted) {
      if(current!=section) {out.push_back("");out.push_back("["+section+"]");}
      out.push_back(key+" = "+value);
    }
    lines=std::move(out);
  }
  void save() const {
    std::string text;for(const auto& line:lines)text+=line+'\n';
    write_atomic(path,text);
  }
};
// Dolphin applies its keyboard defaults only when GCPadNew.ini has no sections.
// A [GCPad1] without a Device (for example one holding only dead zones) leaves
// controller 1 unmapped. Automatic controls write a complete profile that takes
// the keyboard and, when one is connected, a gamepad at the same time.
inline std::string automatic_controls(const std::string& gamepad,int dead_zone) {
#ifdef __APPLE__
  const std::string keyboard="Quartz/0/Keyboard & Mouse";const char* arrow=" Arrow";
#else
  const std::string keyboard="XInput2/0/Virtual core pointer";const char* arrow="";
#endif
  bool pad=!gamepad.empty() && gamepad.find_first_of("`\r\n")==std::string::npos;
  struct Binding {std::string key,keys,buttons;};
  std::vector<Binding> bindings={
    {"Buttons/A","X","Button A"},{"Buttons/B","Z","Button B"},{"Buttons/X","C","Button X"},
    {"Buttons/Y","S","Button Y"},{"Buttons/Z","D","Shoulder R"},{"Buttons/Start","Return","Start"},
    {"Main Stick/Up",std::string("Up")+arrow,"Left Y+"},{"Main Stick/Down",std::string("Down")+arrow,"Left Y-"},
    {"Main Stick/Left",std::string("Left")+arrow,"Left X-"},{"Main Stick/Right",std::string("Right")+arrow,"Left X+"},
    {"C-Stick/Up","I","Right Y+"},{"C-Stick/Down","K","Right Y-"},{"C-Stick/Left","J","Right X-"},{"C-Stick/Right","L","Right X+"},
    {"Triggers/L","Q","Trigger L"},{"Triggers/R","W","Trigger R"},{"Triggers/L-Analog","Q","Trigger L"},{"Triggers/R-Analog","W","Trigger R"},
    {"D-Pad/Up","T","Pad N"},{"D-Pad/Down","G","Pad S"},{"D-Pad/Left","F","Pad W"},{"D-Pad/Right","H","Pad E"}};
  std::string out="[GCPad1]\nDevice = "+(pad?gamepad:keyboard)+"\n";
  for(const auto& b:bindings)
    out+=b.key+" = "+(pad?"`"+b.buttons+"` | `"+keyboard+":"+b.keys+"`":"`"+b.keys+"`")+"\n";
  if(pad)out+="Main Stick/Calibration = 100.00\nC-Stick/Calibration = 100.00\nRumble/Motor = `Motor L` | `Motor R`\n";
  out+="Main Stick/Dead Zone = "+std::to_string(dead_zone)+"\nC-Stick/Dead Zone = "+std::to_string(dead_zone)+"\n";
  return out+"[GCPad2]\n[GCPad3]\n[GCPad4]\n";
}
inline void write_automatic_controls(const fs::path& user,const std::string& gamepad,int dead_zone) {
  write_atomic(user/"Config/GCPadNew.ini",automatic_controls(gamepad,dead_zone));
}
struct Settings {
#ifdef __APPLE__
  std::string backend="Metal";
#else
  std::string backend="Vulkan";
#endif
  int scale=1, anisotropy=-1, volume=100, speed=0, framerate=0;
  bool fullscreen=false, fps=true, vsync=true, textures=false, widescreen=false, auto_controls=true;
  // Which game Play starts: 0 the older recompiled game, 1 the native source port
  // (default). A saved choice is kept, since each engine has its own memory card. msaa (1, 2, 4 or 8) applies to the native port only.
  int backend_kind=1, msaa=1;
  struct Option {const char* key;int value,lo,hi;};
  std::vector<Option> options={
    {"BattleSpeed",0,0,2},{"TextSpeed",0,0,2},{"SkipLogos",0,0,1},
    {"CameraDistance",100,75,150},{"CameraSensitivity",100,25,200},{"FreeCamera",0,0,1},
    {"UiScale",100,80,120},{"UiEdges",0,0,1},{"Music",100,0,100},{"Effects",100,0,100},
    {"Cries",100,0,100},{"ReduceFlashes",0,0,1},{"ReduceShake",0,0,1},{"HighContrast",0,0,1},
    {"SaveSlot",0,0,4},{"NativeSlot",0,0,4},{"BackupMinutes",5,0,30},{"RecoveryMinutes",0,0,30},
    {"DeadZone",15,0,50},{"PromptStyle",0,0,2},
    {"CatchRate",0,0,3},{"SnagRetry",0,0,1},{"PurifySpeed",0,0,3},{"HmForget",0,0,1},
    {"ExpRate",0,0,3},{"ExpShare",0,0,1},{"InfiniteItems",0,0,1},{"KeepMoney",0,0,1},
    {"NoSpotEncounters",0,0,1},{"WalkThroughWalls",0,0,1}};
  int& option(const std::string& key){for(auto& o:options)if(key==o.key)return o.value;throw std::runtime_error("Unknown option: "+key);}
  int option(const std::string& key)const{for(auto& o:options)if(key==o.key)return o.value;throw std::runtime_error("Unknown option: "+key);}
  void export_environment()const {
    for(const auto& o:options){auto key=std::string("XD_")+o.key;setenv(key.c_str(),std::to_string(o.value).c_str(),1);}
  }
  static fs::path card_path(const fs::path& user,int slot) {
    return slot==0?user/"GC/USA/Card A":user/"SaveSlots"/("slot-"+std::to_string(slot+1))/"USA";
  }
  static Settings load(const fs::path& user) {
    Settings s; Ini own(user/"xd-settings.ini"), front(user/"config.ini"), gfx(user/"Config/GFX.ini"), main(user/"Config/Dolphin.ini");
    auto configured=front.get("Video","backend",s.backend);
#ifdef __APPLE__
    if(configured=="Vulkan") configured="Metal";
#endif
    s.backend=own.get("Launcher","Renderer",configured);
    s.scale=own.number("Launcher","Scale",1,1,6);
    // Import existing resolution until a scale is explicitly saved by this menu.
    if(own.get("Launcher","Scale","").empty()) {
      auto resolution=front.get("Video","resolution","640x528");
      const std::map<std::string,int> names={{"640x528",1},{"1280x720",2},{"1920x1080",3},{"2560x1440",4},{"3840x2160",6}};
      if(auto it=names.find(resolution);it!=names.end())s.scale=it->second;
      for(int scale=1;scale<=6;scale++)
        if(resolution==std::to_string(640*scale)+"x"+std::to_string(528*scale))s.scale=scale;
    }
    s.fullscreen=front.get("Video","fullscreen","false")=="true";
    s.fps=front.get("Video","show_fps_in_title","true")=="true";
    s.vsync=gfx.get("Hardware","VSync","True")=="True";
    s.anisotropy=gfx.number("Enhancements","MaxAnisotropy",-1,-1,4);
    s.textures=gfx.get("Settings","HiresTextures","False")=="True";
    s.framerate=own.number("Launcher","Framerate",0,0,1);
    s.widescreen=own.get("Launcher","Widescreen","False")=="True";
    s.backend_kind=own.get("Launcher","Backend","Native")=="Native"?1:0;
    s.msaa=own.number("Launcher","NativeMsaa",1,1,8);if(s.msaa&(s.msaa-1))s.msaa=1;
    s.volume=main.number("DSP","Volume",100,0,100);
    auto speed=main.get("Core","EmulationSpeed","1.0");
    s.speed=speed=="1.5"?1:speed=="2.0"?2:0;
    Ini pad(user/"Config/GCPadNew.ini");
    for(auto& o:s.options)if(std::string(o.key)=="DeadZone")o.value=pad.number("GCPad1","Main Stick/Dead Zone",15,0,50);
    // Keep a profile someone already mapped; otherwise the launcher maps controls.
    auto controls=own.get("Launcher","Controls","");
    s.auto_controls=controls.empty()?pad.get("GCPad1","Device","").empty():controls=="Automatic";
    for(auto& o:s.options)o.value=own.number("Enhancements",o.key,o.value,o.lo,o.hi);
    return s;
  }
  void save(const fs::path& user) const {
    Ini own(user/"xd-settings.ini"), front(user/"config.ini"), gfx(user/"Config/GFX.ini"), main(user/"Config/Dolphin.ini"), game(user/"GameSettings/GXXE01.ini");
    int previous_slot=own.number("Enhancements","SaveSlot",0,0,4);
    for(const auto& o:options)own.set("Enhancements",o.key,std::to_string(std::clamp(o.value,o.lo,o.hi)));
    // Slot 1 uses the existing card. Extra slots never replace its files.
    if(option("SaveSlot")!=0 || previous_slot!=0) {
      auto card=card_path(fs::absolute(user),option("SaveSlot"));fs::create_directories(card);
      main.set("Core","GCIFolderAPath",option("SaveSlot")==0?"":card.string());
    }
    own.set("Launcher","Framerate",std::to_string(framerate));
    own.set("Launcher","Controls",auto_controls?"Automatic":"Custom");
    own.set("Launcher","Widescreen",widescreen?"True":"False");
    own.set("Launcher","Backend",backend_kind==1?"Native":"Recomp");
    own.set("Launcher","NativeMsaa",std::to_string(msaa));
    own.set("Launcher","Renderer",backend); own.set("Launcher","Scale",std::to_string(scale));
    front.set("Video","resolution",std::to_string(640*scale)+"x"+std::to_string(528*scale));
    // Upstream's frontend parser accepts Vulkan/OGL only. The selected Metal
    // backend travels through --graphics; do not write an unreadable config.
    front.set("Video","backend",backend=="Metal"?"Vulkan":backend);
    front.set("Video","fullscreen",fullscreen?"true":"false");
    front.set("Video","show_fps_in_title",fps?"true":"false");
    gfx.set("Settings","AspectRatio",widescreen?"1":"2");
    gfx.set("Settings","wideScreenHack","False");
    gfx.set("Hardware","VSync",vsync?"True":"False");
    gfx.set("Enhancements","MaxAnisotropy",std::to_string(anisotropy));
    gfx.set("Settings","HiresTextures",textures?"True":"False");
    main.set("DSP","Volume",std::to_string(volume));
    main.set("Core","EmulationSpeed",speed==1?"1.5":speed==2?"2.0":"1.0");
    game.set("Video_Settings","SafeTextureCacheColorSamples","0");
    auto pad_path=user/"Config/GCPadNew.ini";
    if(fs::is_regular_file(pad_path)) {
      Ini pad(pad_path);pad.set("GCPad1","Main Stick/Dead Zone",std::to_string(option("DeadZone")));
      pad.set("GCPad1","C-Stick/Dead Zone",std::to_string(option("DeadZone")));pad.save();
    }
    gfx.save();main.save();game.save();front.save();own.save();
  }
};
// Play options for the native source port (port/src/host/options.cpp).
// The port rejects unknown keys, so only keys it accepts are written. Shared
// options come from the recomp settings: framerate, widescreen, fullscreen, scale (as
// internal resolution, N x 640x480), anisotropy, volume, text and battle speed. VSync is
// left at the port's default: it paces frames itself and presents without tearing. Paths are absolute
// so the result does not depend on the port's working directory. Nothing here
// touches Dolphin configuration.
inline std::string native_ini(const Settings& s,const fs::path& disc,const fs::path& card) {
  for(const auto& path:{disc,card})
    if(path.empty() || path.string().find_first_of("\r\n")!=std::string::npos)
      throw std::runtime_error("Unusable path for the native port: "+path.string());
  auto on=[](bool v){return std::string(v?"on":"off");};
  std::string out=std::string("# Written by Galeforce ")+SettingsVersion+" each time Play starts the native port.\n"
    "# Edits here are replaced; change these options in Galeforce.\n";
  out+="fps60 = "+on(s.framerate==1)+"\n";
  out+="widescreen = "+on(s.widescreen)+"\n";
  out+="fullscreen = "+on(s.fullscreen)+"\n";
  // Widescreen follows the window's shape, and the port's default window is 4:3.
  if(s.widescreen)out+="window = 1280x720\n";
  // "Instant" dialogue exists only in the recomp; Fast is the port's quickest.
  out+=std::string("text_speed = ")+(s.option("TextSpeed")>0?"fast":"normal")+"\n";
  const char* battle[]={"1","1.5","2"};
  out+=std::string("battle_speed = ")+battle[std::clamp(s.option("BattleSpeed"),0,2)]+"\n";
  out+="volume = "+std::to_string(std::clamp(s.volume,0,100))+"\n";
  int msaa=s.msaa;if(msaa<1 || msaa>8 || (msaa&(msaa-1)))msaa=1;
  out+="msaa = "+std::to_string(msaa)+"\n";
  // The recomp's Dolphin levels 0-4 are 1x-16x; "game default" (-1) keeps the port's own default.
  if(s.anisotropy>=0)out+="anisotropy = "+std::to_string(1<<std::clamp(s.anisotropy,0,4))+"\n";
  out+="internal_scale = "+std::to_string(std::clamp(s.scale,1,6))+"\n";
  out+="disc = "+fs::absolute(disc).string()+"\n";
  out+="card_a = "+fs::absolute(card).string()+"\n";
  return out;
}
}
