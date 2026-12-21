#pragma once
// First-run game preparation for the packaged launcher: verify the player's disc,
// extract it, translate main.dol and build the native game module with the
// toolchain bundled in the application. Nothing here downloads game data.
#include "settings.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#ifndef _WIN32
#include <signal.h>
#include <spawn.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif
namespace xd::setup {
namespace fs = std::filesystem;
#ifdef _WIN32
// Disc checks, readiness and native lookup are portable. Running the bundled
// tools (extraction, translation and the module build) is POSIX-only for now:
// on Windows the worker stops with a message where the first tool would run.
using pid_t = int;
inline constexpr char UnsupportedSetup[] =
  "Preparing the game from a disc isn't available on Windows yet. Extract the disc to extracted/GXXE01 instead.";
#endif
inline constexpr char GameId[] = "GXXE01";
inline constexpr char DolSha1[] = "ff9e752ead9914af0b363ae6c831a34ccce189d2";
#ifdef __APPLE__
inline constexpr char ModuleName[] = "gGXXE01_recomp.dylib";
#else
inline constexpr char ModuleName[] = "gGXXE01_recomp.so";
#endif

// The native source port preview (feat/native-port). Galeforce offers it only
// when the executable and its renderer library sit together in one of these
// places, first match wins:
//   1. an explicit --native PATH given to the launcher (renderer beside it);
//   2. the launcher's own directory, for a package that ships the port;
//   3. the local development build under the working directory, which
//      ./xd settings sets to the checkout.
// A release never contains the port: it embeds game data, like the recomp module.
#ifdef _WIN32
inline constexpr char NativeName[] = "xd-native.exe", NativeRenderer[] = "xdrender.dll", NativeDevDir[] = "build/port/guest-win";
#elif defined(__APPLE__)
inline constexpr char NativeName[] = "xd-native", NativeRenderer[] = "libxdrender.dylib", NativeDevDir[] = "build/port/guest";
#else
inline constexpr char NativeName[] = "xd-native", NativeRenderer[] = "libxdrender.so", NativeDevDir[] = "build/port/guest";
#endif
inline fs::path find_native(const fs::path& explicit_path,const fs::path& launcher_dir) {
  std::error_code ec;
  auto usable=[&](const fs::path& exe){return fs::is_regular_file(exe,ec) && fs::is_regular_file(exe.parent_path()/NativeRenderer,ec);};
  if(!explicit_path.empty())return usable(explicit_path)?fs::absolute(explicit_path):fs::path{};
  for(const auto& dir:{launcher_dir,fs::path(NativeDevDir)})
    if(!dir.empty() && usable(dir/NativeName))return fs::absolute(dir/NativeName);
  return {};
}

class Sha1 {
  std::uint32_t h[5]{0x67452301,0xEFCDAB89,0x98BADCFE,0x10325476,0xC3D2E1F0};
  unsigned char block[64]{};std::size_t used=0;std::uint64_t bits=0;
  static std::uint32_t rotl(std::uint32_t v,int n){return (v<<n)|(v>>(32-n));}
  void compress() {
    std::uint32_t w[80];
    for(int i=0;i<16;i++)w[i]=std::uint32_t(block[i*4])<<24|std::uint32_t(block[i*4+1])<<16|std::uint32_t(block[i*4+2])<<8|block[i*4+3];
    for(int i=16;i<80;i++)w[i]=rotl(w[i-3]^w[i-8]^w[i-14]^w[i-16],1);
    auto a=h[0],b=h[1],c=h[2],d=h[3],e=h[4];
    for(int i=0;i<80;i++) {
      std::uint32_t f,k;
      if(i<20){f=(b&c)|(~b&d);k=0x5A827999;}else if(i<40){f=b^c^d;k=0x6ED9EBA1;}
      else if(i<60){f=(b&c)|(b&d)|(c&d);k=0x8F1BBCDC;}else{f=b^c^d;k=0xCA62C1D6;}
      auto t=rotl(a,5)+f+e+k+w[i];e=d;d=c;c=rotl(b,30);b=a;a=t;
    }
    h[0]+=a;h[1]+=b;h[2]+=c;h[3]+=d;h[4]+=e;
  }
public:
  void update(const void* data,std::size_t size) {
    auto* p=static_cast<const unsigned char*>(data);bits+=std::uint64_t(size)*8;
    while(size){auto n=std::min(size,64-used);std::memcpy(block+used,p,n);used+=n;p+=n;size-=n;if(used==64){compress();used=0;}}
  }
  std::string hex() {
    auto total=bits;unsigned char pad=0x80;update(&pad,1);pad=0;
    while(used!=56)update(&pad,1);
    for(int i=7;i>=0;i--){unsigned char b=static_cast<unsigned char>(total>>(i*8));update(&b,1);}
    std::string out;char buffer[9];
    for(auto v:h){std::snprintf(buffer,sizeof(buffer),"%08x",v);out+=buffer;}
    return out;
  }
};
inline std::string sha1_file(const fs::path& path) {
  std::ifstream f(path,std::ios::binary);if(!f)throw std::runtime_error("Cannot read "+path.string());
  Sha1 sha;std::vector<char> buffer(1<<16);
  while(f){f.read(buffer.data(),buffer.size());sha.update(buffer.data(),static_cast<std::size_t>(f.gcount()));}
  return sha.hex();
}

// Reads the game ID without extracting. Returns nothing for formats whose
// header is compressed (GCZ, for example); extraction verifies those afterwards.
inline std::optional<std::string> disc_id(const fs::path& path) {
  std::ifstream f(path,std::ios::binary);if(!f)throw std::runtime_error("Cannot open "+path.string());
  auto read_at=[&](std::streamoff offset,std::size_t size){std::string s(size,'\0');f.clear();f.seekg(offset);f.read(s.data(),size);return f.gcount()==std::streamsize(size)?s:std::string();};
  auto magic=read_at(0,4);
  std::streamoff at=0;
  if(magic=="RVZ\x01" || magic=="WIA\x01")at=0x58;  // WIA disc struct follows the 0x48-byte file header.
  else if(magic=="CISO")at=0x8000;
  else if(magic=="\x01\xC0\x0B\xB1")return std::nullopt;  // GCZ: compressed header.
  auto id=read_at(at,6);
  if(id.size()!=6 || !std::all_of(id.begin(),id.end(),[](char c){return std::isalnum(static_cast<unsigned char>(c));}))return std::nullopt;
  return id;
}
inline std::string describe_wrong_disc(const std::string& id) {
  if(id=="GXXP01")return "This is the European release of Pokémon XD. Only the USA release (GXXE01) is supported for now.";
  if(id=="GXXJ01")return "This is the Japanese release of Pokémon XD. Only the USA release (GXXE01) is supported for now.";
  return "This disc is "+id+", not Pokémon XD: Gale of Darkness (USA, GXXE01).";
}

// Returns an empty string when the extracted game is the supported retail release.
inline std::string verify_game(const fs::path& game) {
  std::error_code ec;
  if(!fs::is_regular_file(game/"sys/main.dol",ec))return "The game files are missing.";
  std::ifstream boot(game/"sys/boot.bin",std::ios::binary);char id[6]{};boot.read(id,6);
  if(boot.gcount()!=6 || std::string(id,6)!=GameId)return "The extracted disc is not Pokémon XD (USA).";
  if(!fs::is_directory(game/"files",ec))return "The extracted disc has no game data folder.";
  if(sha1_file(game/"sys/main.dol")!=DolSha1)return "This copy of Pokémon XD has a modified or unsupported main executable.";
  return {};
}

// Port of module-template/gen_module_tables.py; the module ABI tables must match it.
inline std::string module_tables(const std::string& header,const std::string& smc,const std::vector<unsigned char>& dol) {
  auto hex=[](const std::string& s){return static_cast<std::uint32_t>(std::stoul(s,nullptr,16));};
  std::set<std::pair<std::uint32_t,std::uint32_t>> unique;
  std::regex guard(R"(address >= (0x[0-9A-Fa-f]+)u && address < (0x[0-9A-Fa-f]+)u)");
  for(std::sregex_iterator i(header.begin(),header.end(),guard),end;i!=end;++i)unique.insert({hex((*i)[1]),hex((*i)[2])});
  std::regex table(R"(u32\s+offset\s*=\s*address\s*-\s*(0x[0-9A-Fa-f]+)u\s*;\s*if\s*\(\s*offset\s*<\s*(0x[0-9A-Fa-f]+)u)");
  for(std::sregex_iterator i(header.begin(),header.end(),table),end;i!=end;++i){auto a=hex((*i)[1]);unique.insert({a,a+hex((*i)[2])});}
  if(unique.empty())throw std::runtime_error("The translated code has no coverage ranges.");
  std::vector<std::pair<std::uint32_t,std::uint32_t>> code(unique.begin(),unique.end());
  std::vector<std::uint32_t> funcs;
  std::regex func(R"(void func_([0-9A-Fa-f]{8})\(CPUState\* ctx\);)");
  for(std::sregex_iterator i(header.begin(),header.end(),func),end;i!=end;++i)funcs.push_back(hex((*i)[1]));
  std::sort(funcs.begin(),funcs.end());
  if(funcs.empty())throw std::runtime_error("The translated code has no functions.");
  std::vector<std::pair<std::uint32_t,std::uint32_t>> chunks;
  for(std::size_t i=0;i<funcs.size();i++) {
    auto it=std::find_if(code.begin(),code.end(),[&](auto& r){return r.first<=funcs[i] && funcs[i]<r.second;});
    if(it==code.end())throw std::runtime_error("Translated function outside coverage ranges.");
    auto end=it->second;
    if(i+1<funcs.size() && it->first<=funcs[i+1] && funcs[i+1]<it->second)end=funcs[i+1];
    chunks.push_back({funcs[i],end});
  }
  std::vector<std::pair<std::uint32_t,std::uint32_t>> smc_ranges;
  std::istringstream lines(smc);std::regex smc_line(R"(^(0x[0-9A-Fa-f]+)-(0x[0-9A-Fa-f]+))");
  for(std::string line;std::getline(lines,line);) {
    auto a=line.find_first_not_of(" \t\r\n\f\v");if(a==std::string::npos)continue;line=line.substr(a);
    std::smatch m;if(std::regex_search(line,m,smc_line))smc_ranges.push_back({hex(m[1]),hex(m[2])+4});
  }
  std::sort(smc_ranges.begin(),smc_ranges.end());
  auto be32=[&](std::size_t off)->std::uint32_t{
    if(off+4>dol.size())throw std::runtime_error("The main executable is truncated.");
    return std::uint32_t(dol[off])<<24|std::uint32_t(dol[off+1])<<16|std::uint32_t(dol[off+2])<<8|dol[off+3];};
  struct Section{std::uint32_t address,size,offset;};std::vector<Section> sections;
  for(int i=0;i<18;i++){auto off=be32(i*4),address=be32(0x48+i*4),size=be32(0x90+i*4);if(off && address && size)sections.push_back({address,size,off});}
  auto fnv=[&](std::uint32_t start,std::uint32_t end){
    for(auto& s:sections)if(s.address<=start && std::uint64_t(end)<=std::uint64_t(s.address)+s.size) {
      std::size_t lo=s.offset+(start-s.address),hi=lo+(end-start);
      if(hi>dol.size())break;
      std::uint64_t h=0xCBF29CE484222325ull;for(auto i=lo;i<hi;i++){h^=dol[i];h*=0x100000001B3ull;}return h;
    }
    throw std::runtime_error("A translated chunk is not inside one executable section.");};
  std::string out="// Generated by gen_module_tables.py — do not edit.\n";char buffer[64];
  auto ranges=[&](const char* name,const auto& list,const char* count,const char* empty){
    out+=std::string("static const StaticRecompRange ")+name+"[] = {\n";
    for(auto& [a,b]:list){std::snprintf(buffer,sizeof(buffer),"    {0x%08X""u, 0x%08X""u},\n",a,b);out+=buffer;}
    if(list.empty() && empty)out+=empty;
    out+="};\n";out+=std::string("#define ")+count+" "+std::to_string(list.size())+"u\n";};
  ranges("s_code_ranges",code,"MODULE_CODE_RANGE_COUNT",nullptr);
  ranges("s_smc_ranges",smc_ranges,"MODULE_SMC_RANGE_COUNT","    {0u, 0u}, /* C and MSVC do not support zero-sized arrays. */\n");
  ranges("s_chunk_ranges",chunks,"MODULE_CHUNK_RANGE_COUNT",nullptr);
  out+="static const u64 s_chunk_hashes[] = {\n";
  for(auto& [a,b]:chunks){std::snprintf(buffer,sizeof(buffer),"    0x%016llX""u,\n",static_cast<unsigned long long>(fnv(a,b)));out+=buffer;}
  out+="};\n";
  return out;
}

inline std::string read_text(const fs::path& path) {
  std::ifstream f(path,std::ios::binary);if(!f)throw std::runtime_error("Cannot read "+path.string());
  return {std::istreambuf_iterator<char>(f),{}};
}

// Bundled tools live in the application; prepared game files live in the profile.
struct Layout {
  fs::path resources,data;
  fs::path root() const {return data/"Game";}
  fs::path game() const {return root()/GameId;}
  fs::path work() const {return root()/"build";}
  fs::path module() const {return root()/ModuleName;}
  fs::path stamp() const {return root()/"ready.txt";}
  fs::path tool(const char* name) const {return resources/"tools"/name;}
  fs::path toolchain() const {return resources/"toolchain";}
  fs::path support() const {return resources/"recomp";}
  bool bundled() const {return !resources.empty() && fs::is_regular_file(tool("dolrecomp")) && fs::is_regular_file(toolchain()/"bin/clang");}
  std::string build_id() const {
    try{auto id=read_text(support()/"build-id.txt");id.erase(id.find_last_not_of(" \r\n\t")+1);return id;}catch(...){return "development";}
  }
  std::string expected_stamp() const {return std::string("dol=")+DolSha1+"\nrecomp="+build_id()+"\n";}
  // Fast check used at startup; verify_game() hashes the executable as well.
  bool ready() const {
    std::error_code ec;
    if(!fs::is_regular_file(module(),ec) || !fs::is_regular_file(game()/"sys/main.dol",ec))return false;
    try{return read_text(stamp())==expected_stamp();}catch(...){return false;}
  }
};

class Job {
public:
  struct Status {std::string step;int index=0,count=4;double progress=-1;bool running=false,failed=false,done=false;std::string error;};
  ~Job(){cancel();if(worker.joinable())worker.join();}
  void start(Layout layout,fs::path disc) {
    if(worker.joinable())worker.join();
    {std::lock_guard lock(mutex);state=Status{};state.running=true;lines.clear();}
    cancelled=false;
    worker=std::thread([this,layout=std::move(layout),disc=std::move(disc)]{run(layout,disc);});
  }
  void cancel() {
    cancelled=true;std::lock_guard lock(mutex);
#ifndef _WIN32
    for(auto pid:active)kill(-pid,SIGTERM);
#endif
  }
  Status status() {std::lock_guard lock(mutex);return state;}
  std::vector<std::string> log() {std::lock_guard lock(mutex);return lines;}
private:
  std::thread worker;std::mutex mutex;Status state;std::vector<std::string> lines;
  std::vector<pid_t> active;std::atomic<bool> cancelled{false};fs::path log_path;
  void say(const std::string& text) {
    std::lock_guard lock(mutex);lines.push_back(text);if(lines.size()>400)lines.erase(lines.begin(),lines.begin()+100);
    if(!log_path.empty()){std::ofstream f(log_path,std::ios::app);f<<text<<'\n';}
  }
  void step(int index,const std::string& name) {
    check();std::lock_guard lock(mutex);state.index=index;state.step=name;state.progress=-1;
    if(!log_path.empty()){std::ofstream f(log_path,std::ios::app);f<<"\n== "<<name<<'\n';}
  }
  void progress(double value){std::lock_guard lock(mutex);state.progress=value;}
  void check(){if(cancelled)throw std::runtime_error("Setup was cancelled. Your disc and any finished steps were kept.");}
#ifdef _WIN32
  void command(const std::vector<std::string>&,const std::string&){check();throw std::runtime_error(UnsupportedSetup);}
#else
  pid_t spawn(const std::vector<std::string>& args,int output) {
    posix_spawn_file_actions_t actions;posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions,output,STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions,output,STDERR_FILENO);
    posix_spawnattr_t attributes;posix_spawnattr_init(&attributes);
    posix_spawnattr_setflags(&attributes,POSIX_SPAWN_SETPGROUP);posix_spawnattr_setpgroup(&attributes,0);
    std::vector<char*> argv;for(auto& a:args)argv.push_back(const_cast<char*>(a.c_str()));argv.push_back(nullptr);
    pid_t pid=0;
    std::lock_guard lock(mutex);
    int result=cancelled?ECANCELED:posix_spawn(&pid,argv[0],&actions,&attributes,argv.data(),environ);
    posix_spawn_file_actions_destroy(&actions);posix_spawnattr_destroy(&attributes);
    if(result==ECANCELED)throw std::runtime_error("Setup was cancelled. Your disc and any finished steps were kept.");
    if(result)throw std::runtime_error("Could not start "+fs::path(args[0]).filename().string()+": "+std::strerror(result));
    active.push_back(pid);return pid;
  }
  int reap(pid_t pid,bool block) {
    int code=0;pid_t ended;
    do ended=waitpid(pid,&code,block?0:WNOHANG);while(ended<0 && errno==EINTR);
    if(ended==0)return -2;
    std::lock_guard lock(mutex);active.erase(std::remove(active.begin(),active.end(),pid),active.end());
    return ended==pid && WIFEXITED(code)?WEXITSTATUS(code):-1;
  }
  // Runs one tool and streams its output into the setup log.
  void command(const std::vector<std::string>& args,const std::string& failure) {
    check();say("$ "+args[0].substr(args[0].find_last_of('/')+1));
    int pipe_fds[2];if(pipe(pipe_fds))throw std::runtime_error("Could not start a setup tool.");
    fcntl(pipe_fds[0],F_SETFD,FD_CLOEXEC);
    pid_t pid;
    try{pid=spawn(args,pipe_fds[1]);}catch(...){close(pipe_fds[0]);close(pipe_fds[1]);throw;}
    close(pipe_fds[1]);
    std::string pending;char buffer[4096];ssize_t n;
    while((n=read(pipe_fds[0],buffer,sizeof(buffer)))!=0) {
      if(n<0){if(errno==EINTR)continue;break;}
      pending.append(buffer,n);
      for(std::size_t eol;(eol=pending.find_first_of("\r\n"))!=std::string::npos;pending.erase(0,eol+1))
        if(eol)say(pending.substr(0,eol));
    }
    if(!pending.empty())say(pending);
    close(pipe_fds[0]);
    int code=reap(pid,true);check();
    if(code)throw std::runtime_error(failure);
  }
#endif
  void run(const Layout& layout,const fs::path& disc) {
    try {
      fs::create_directories(layout.root());fs::create_directories(layout.data/"Logs");
      log_path=layout.data/"Logs/setup.log";
      say("Galeforce setup, recompiler build "+layout.build_id());
      if(!layout.bundled())throw std::runtime_error("This launcher was built without its setup tools. Use the packaged app.");
      step(1,"Checking your disc");
      if(!disc.empty()) {
        auto id=disc_id(disc);
        if(id && *id!=GameId)throw std::runtime_error(describe_wrong_disc(*id));
        if(fs::space(layout.root()).available<std::uintmax_t(3)<<30)
          throw std::runtime_error("Setup needs about 3 GB of free disk space for the game files and native code.");
      } else if(!verify_game(layout.game()).empty())throw std::runtime_error("Choose your Pokémon XD disc image to continue.");
      if(!disc.empty()) {
        step(2,"Extracting game files");
        auto partial=layout.root()/(std::string(GameId)+".partial");fs::remove_all(partial);
        command({layout.tool("dtk").string(),"disc","extract","-q",disc.string(),partial.string()},
                "The disc image could not be read. Make sure it is a complete, unmodified dump.");
        auto problem=verify_game(partial);
        if(!problem.empty()){fs::remove_all(partial);throw std::runtime_error(problem);}
        fs::remove(layout.stamp());
        if(fs::exists(layout.game())){auto previous=layout.root()/(std::string(GameId)+".previous");fs::remove_all(previous);fs::rename(layout.game(),previous);fs::rename(partial,layout.game());fs::remove_all(previous);}
        else fs::rename(partial,layout.game());
        say("Verified Pokémon XD (USA).");
      }
      fs::remove(layout.stamp());
      unsigned jobs=std::max(1u,std::thread::hardware_concurrency());
      step(3,"Translating game code");
      auto work=layout.work();fs::remove_all(work);fs::create_directories(work/"obj");
      command({layout.tool("dolrecomp").string(),"--gamecube","-j"+std::to_string(jobs),(layout.game()/"sys/main.dol").string(),(work/"translate").string()},
              "Game code translation failed. Send the setup log with a bug report.");
      auto generated=work/"translate/generated";
      auto header=read_text(generated/"generated.h");
      auto dol_text=read_text(layout.game()/"sys/main.dol");std::vector<unsigned char> dol(dol_text.begin(),dol_text.end());
      write_atomic(work/"module_tables.inc",module_tables(header,read_text(generated/"generated_smc.txt"),dol));
      step(4,"Building native code");
      build(layout,generated,header,jobs);
      check_module(layout.work()/ModuleName);
      fs::rename(layout.work()/ModuleName,layout.module());
      write_atomic(layout.stamp(),layout.expected_stamp());
      fs::remove_all(work);
      say("Your game is ready.");
      std::lock_guard lock(mutex);state.running=false;state.done=true;state.progress=1;
    } catch(const std::exception& e) {
      say(std::string("Setup stopped: ")+e.what());
      std::lock_guard lock(mutex);state.running=false;state.failed=true;state.error=e.what();
    }
  }
#ifdef _WIN32
  void build(const Layout&,const fs::path&,const std::string&,unsigned){throw std::runtime_error(UnsupportedSetup);}
  void check_module(const fs::path&){throw std::runtime_error(UnsupportedSetup);}
#else
  void build(const Layout& layout,const fs::path& generated,const std::string& header,unsigned jobs) {
    auto support=layout.support(),toolchain=layout.toolchain(),work=layout.work();
    fs::path builtin;
    for(auto& entry:fs::directory_iterator(toolchain/"lib/clang"))if(fs::is_directory(entry.path()/"include"))builtin=entry.path()/"include";
    if(builtin.empty())throw std::runtime_error("The bundled compiler is incomplete. Reinstall the app.");
    std::vector<fs::path> sources;
    for(auto& entry:fs::directory_iterator(generated/"chunks"))if(entry.path().extension()==".c")sources.push_back(entry.path());
    std::sort(sources.begin(),sources.end());
    if(sources.empty())throw std::runtime_error("The translator produced no game code.");
    for(auto& entry:fs::directory_iterator(support/"GXRuntime/src/core"))if(entry.path().extension()==".c")sources.push_back(entry.path());
    sources.push_back(support/"module_export.c");
#ifdef __APPLE__
    std::vector<std::string> base={(toolchain/"bin/clang").string(),"-target","arm64-apple-macos11"};
#else
    std::vector<std::string> base={(toolchain/"bin/clang").string(),"-target","x86_64-unknown-linux-gnu"};
#endif
    // Matches module-template: -O2, ThinLTO, strict floating point, hidden symbols.
    for(std::string flag:{"-std=gnu11","-O2","-DNDEBUG","-flto=thin","-ffp-contract=off","-fno-fast-math","-fvisibility=hidden","-fPIC","-w","-nostdinc"})base.push_back(flag);
    for(auto& dir:{builtin,toolchain/"include"}){base.push_back("-isystem");base.push_back(dir.string());}
    for(auto& dir:{generated,support/"GXRuntime/include",support,work})base.push_back("-I"+dir.string());
    base.push_back("-DMODULE_GAME_ID=\"GXXE01\"");base.push_back("-DDOLRECOMP_CPU_HEADER=\"core/cpu.h\"");
    if(header.find("dolrecomp_call__x86_64_v3")!=std::string::npos)base.push_back("-DDOLRECOMP_MODULE_HAVE_X86_64_V3=1");
    say("Compiling "+std::to_string(sources.size())+" files with "+std::to_string(jobs)+" jobs.");
    std::vector<fs::path> objects;std::map<pid_t,std::pair<fs::path,int>> running;std::size_t next=0,finished=0;
    auto stop_all=[&]{for(auto& [pid,item]:running){kill(-pid,SIGTERM);reap(pid,true);close(item.second);}running.clear();};
    try {
      while(finished<sources.size()) {
        check();
        while(next<sources.size() && running.size()<jobs) {
          auto& source=sources[next];
          auto object=work/"obj"/(std::to_string(next)+"-"+source.stem().string()+".o");
          auto log=work/"obj"/(std::to_string(next)+".log");
          int fd=open(log.c_str(),O_WRONLY|O_CREAT|O_TRUNC|O_CLOEXEC,0600);
          if(fd<0)throw std::runtime_error("Cannot write build files in "+work.string());
          auto args=base;args.insert(args.end(),{"-c",source.string(),"-o",object.string()});
          try{running[spawn(args,fd)]={log,fd};}catch(...){close(fd);throw;}
          objects.push_back(object);++next;
        }
        bool any=false;
        for(auto it=running.begin();it!=running.end();) {
          int code=reap(it->first,false);
          if(code==-2){++it;continue;}
          close(it->second.second);any=true;
          if(code){check();auto detail=read_text(it->second.first);running.erase(it);say(detail);
            throw std::runtime_error("Building native code failed. Send the setup log with a bug report.");}
          it=running.erase(it);++finished;progress(0.9*finished/sources.size());
        }
        if(!any)std::this_thread::sleep_for(std::chrono::milliseconds(20));
      }
    } catch(...) {stop_all();throw;}
    say("Linking the game module.");
#ifdef __APPLE__
    std::vector<std::string> link={(toolchain/"bin/ld64.lld").string(),"-dylib","-arch","arm64","-platform_version","macos","11.0","11.0",
      "-undefined","dynamic_lookup","-install_name",std::string("@rpath/")+ModuleName};
#else
    std::vector<std::string> link={(toolchain/"bin/ld.lld").string(),"-shared","--version-script="+(support/"module.exports").string(),
      std::string("-soname=")+ModuleName};
#endif
    link.push_back("--thinlto-jobs="+std::to_string(jobs));
    link.insert(link.end(),{"-o",(work/ModuleName).string()});
    // Object lists are long; pass them in a response file.
    std::string response;for(auto& o:objects)response+="\""+o.string()+"\"\n";
    write_atomic(work/"objects.rsp",response);link.push_back("@"+(work/"objects.rsp").string());
    command(link,"Linking native code failed. Send the setup log with a bug report.");
    progress(1);
  }
  // Loads the new module and checks its descriptor before it is used.
  void check_module(const fs::path& module) {
    void* handle=dlopen(module.c_str(),RTLD_NOW|RTLD_LOCAL);
    if(!handle)throw std::runtime_error(std::string("The new game module does not load: ")+dlerror());
    struct Prefix{std::uint32_t abi,cpu_abi,cpu_state_size;char game_id[8];};
    auto get=reinterpret_cast<const Prefix*(*)()>(dlsym(handle,"staticrecomp_get_module"));
    bool valid=get && get() && std::strncmp(get()->game_id,GameId,8)==0;
    dlclose(handle);
    if(!valid)throw std::runtime_error("The new game module failed its self-check.");
  }
#endif
};
}
