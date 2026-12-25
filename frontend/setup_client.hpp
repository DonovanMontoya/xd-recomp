#pragma once
// Runs scripts/setup.py for the launcher and reads its progress, so setup needs no
// browser or terminal. The script writes state.txt in build/setup/app (app_state in
// setup.py); this side only reads it, and creates "cancel" to stop. One process does
// one action. A setup started by another launcher is followed the same way.
#include "launch.hpp"
#include <chrono>
#include <cstdlib>
#include <future>
#include <optional>
#include <sstream>
#include <thread>
namespace xd {
struct SetupNeed {std::string text,command,install;};
struct SetupState {
  bool running=false,checked=false,extracted=false,prepared=false;
  int step=0;double progress=-1;std::string phase,error;
  std::vector<std::string> steps,warnings,lines;std::vector<SetupNeed> missing;
};
inline SetupState parse_setup_state(std::istream& in) {
  SetupState s;std::string row;
  while(std::getline(in,row)) {
    const auto eq=row.find('=');if(eq==std::string::npos)continue;
    const auto key=row.substr(0,eq);std::vector<std::string> values(1);
    for(auto i=eq+1;i<row.size();i++) {
      if(row[i]=='\t')values.emplace_back();
      else if(row[i]=='\\' && i+1<row.size()){const char c=row[++i];values.back()+=c=='n'?'\n':c=='t'?'\t':c;}
      else values.back()+=row[i];
    }
    const auto& v=values[0];
    if(key=="running")s.running=v=="1";else if(key=="checked")s.checked=v=="1";
    else if(key=="extracted")s.extracted=v=="1";else if(key=="prepared")s.prepared=v=="1";
    else if(key=="step")s.step=std::atoi(v.c_str());else if(key=="progress")s.progress=std::atof(v.c_str());
    else if(key=="phase")s.phase=v;else if(key=="error")s.error=v;
    else if(key=="name")s.steps.push_back(v);else if(key=="warning")s.warnings.push_back(v);
    else if(key=="line")s.lines.push_back(v);
    else if(key=="missing"){values.resize(3);s.missing.push_back({values[0],values[1],values[2]});}
  }
  return s;
}
// Waits for child at most this long. Returns whether it ended successfully.
inline bool wait_for(Child child,int milliseconds,bool* ended=nullptr) {
  bool success=false,done=false;
  for(int t=0;!(done=child_ended(child,success)) && t<milliseconds;t+=20)std::this_thread::sleep_for(std::chrono::milliseconds(20));
  if(ended)*ended=done;
  return done && success;
}
// A Python 3.11 or newer that really runs, as the start of a command; empty when
// there is none. Each candidate is started, because the "python" on a new Windows PC
// only points at the Microsoft Store. Setup's own .cache/tools-venv is not used: setup may
// have to make it again.
inline std::vector<std::string> find_python(const fs::path& log) {
  std::vector<std::vector<std::string>> candidates;
#ifdef _WIN32
  for(const wchar_t* name:{L"py.exe",L"python.exe",L"python3.exe"}) {
    wchar_t found[1024];const DWORD n=SearchPathW(nullptr,name,nullptr,1024,found,nullptr);
    if(!n || n>=1024)continue;
    candidates.push_back({fs::path(found).string()});if(name[1]==L'y' && name[2]==L'.')candidates.back().push_back("-3");
  }
  if(const char* local=std::getenv("LOCALAPPDATA"))for(auto version:{"313","314","312","311"})
    candidates.push_back({(fs::path(local)/"Programs/Python"/(std::string("Python")+version)/"python.exe").string()});
#else
  std::vector<fs::path> folders={"/opt/homebrew/bin","/usr/local/bin","/Library/Frameworks/Python.framework/Versions/Current/bin"};
  if(const char* path=std::getenv("PATH")){std::istringstream list(path);for(std::string dir;std::getline(list,dir,':');)if(!dir.empty())folders.push_back(dir);}
#ifndef __APPLE__
  folders.push_back("/usr/bin");
#endif
  for(const auto& dir:folders) {
#ifdef __APPLE__
    // Without the Command Line Tools this one only opens Apple's installer; with them it is too old.
    if(dir=="/usr/bin")continue;
#endif
    for(auto name:{"python3","python3.13","python3.12","python3.11"})candidates.push_back({(dir/name).string()});
  }
#endif
  for(auto command:candidates) {
    std::error_code ec;
    // symlink_status: Windows' Store aliases cannot be followed.
    if(!fs::exists(fs::symlink_status(command[0],ec)))continue;
    auto probe=command;probe.insert(probe.end(),{"-c","import sys; sys.exit(sys.version_info < (3, 11))"});
    try{if(wait_for(spawn_logged(probe,log,"Python"),15000))return command;}catch(const std::runtime_error&){}
  }
  return {};
}
class SetupClient {
public:
  SetupState state;
  bool python_missing=false;
  SetupClient(fs::path checkout_,fs::path log_):checkout(std::move(checkout_)),log(std::move(log_)) {
    if(!checkout.empty()){folder=checkout/"build/setup/app";read();}
    state.running=false;  // Until this session has seen a setup process, the file is history.
  }
  ~SetupClient(){stop();}
  SetupClient(const SetupClient&)=delete;
  SetupClient& operator=(const SetupClient&)=delete;
  bool busy() const{return search.valid() || child || following;}
  // Building or installing, as opposed to only checking this computer.
  bool working() const{return busy() && action!="check";}
  const std::string& current() const{return action;}
  void check(){start("check");}
  void start(const std::string& what,const std::string& disc={}) {
    if(busy() || checkout.empty())return;
    action=what;pending={"--app",folder.string(),"--action",what};
    if(!disc.empty())pending.insert(pending.end(),{"--disc",disc});
    if(what!="check"){state.error.clear();state.step=0;state.progress=-1;state.phase="Starting";state.lines.clear();}
    std::error_code ec;fs::remove(folder/"cancel",ec);cancelled=false;
    if(python.empty())search=std::async(std::launch::async,[out=log]{return find_python(out);});
    else run();
  }
  // Windows can install Python itself; elsewhere the launcher says where to get it.
  void install_python() {
#ifdef _WIN32
    if(busy())return;
    wchar_t found[1024];const DWORD n=SearchPathW(nullptr,L"winget.exe",nullptr,1024,found,nullptr);
    if(!n || n>=1024){state.error="Windows Package Manager is missing. Install Python 3.13 from python.org, then choose Check again.";return;}
    action="install-python";state.error.clear();state.phase="Installing Python 3.13";
    try{child=spawn_logged({fs::path(found).string(),"install","--exact","--id","Python.Python.3.13","--accept-source-agreements","--accept-package-agreements"},log,"the Python installer");}
    catch(const std::exception& e){state.error=e.what();}
#endif
  }
  void cancel(){if(folder.empty())return;std::error_code ec;fs::create_directories(folder,ec);std::ofstream(folder/"cancel");cancelled=true;state.phase="Stopping";}
  // Call once per frame. Returns true when an action has just ended.
  bool poll() {
    if(search.valid()) {
      if(search.wait_for(std::chrono::seconds(0))!=std::future_status::ready)return false;
      python=search.get();python_missing=python.empty();
      if(python_missing)return true;
      run();return !child;
    }
    if(!child && !following)return false;
    const auto now=std::chrono::steady_clock::now();
    if(now-last_read<std::chrono::milliseconds(200))return false;
    last_read=now;
    if(following) {
      read();
      // Its process is not ours, so ask again now and then whether the lock is free.
      if(state.running && now-followed<std::chrono::seconds(10))return false;
      following=false;pending={"--app",folder.string(),"--action","check"};run();return false;
    }
    int code=0;const bool ended=child_status(child,code);
    if(action!="install-python")read();
    if(!ended)return false;
    child={};
    if(code==Busy){following=true;followed=now;action="start";return false;}
    if(action=="install-python") {
      if(code)state.error="Python was not installed. Install Python 3.13 from python.org, then choose Check again.";
      else{python_missing=false;check();}
      return true;
    }
    if(code && state.error.empty())state.error="Setup stopped unexpectedly. Choose Open logs and look at settings.log.";
    state.running=false;return true;
  }
  // Closing the launcher stops its setup; finished work is kept.
  void stop() {
    if(search.valid())search.wait();
    if(!child)return;
    if(action!="install-python")cancel();
    bool ended=false;wait_for(child,action=="install-python"?0:10000,&ended);child={};
  }
private:
  static constexpr int Busy=3;  // RUNNING in setup.py
  static bool child_status(Child process,int& code) {
#ifdef _WIN32
    if(WaitForSingleObject(process,0)!=WAIT_OBJECT_0)return false;
    DWORD value=1;GetExitCodeProcess(process,&value);CloseHandle(process);code=static_cast<int>(value);return true;
#else
    int value=0;if(waitpid(process,&value,WNOHANG)!=process)return false;
    code=WIFEXITED(value)?WEXITSTATUS(value):-1;return true;
#endif
  }
  void read() {
    std::ifstream in(folder/"state.txt",std::ios::binary);
    if(!in)return;
    std::stringstream text;text<<in.rdbuf();in.close();  // Hold the file only briefly: setup replaces it.
    auto next=parse_setup_state(text);
    if(!next.checked){next.checked=state.checked;next.extracted=state.extracted;next.prepared=state.prepared;next.warnings=state.warnings;next.missing=state.missing;}
    if(cancelled && child)next.phase="Stopping";
    state=std::move(next);
  }
  void run() {
    auto command=python;command.push_back((checkout/"scripts/setup.py").string());
    command.insert(command.end(),pending.begin(),pending.end());
    // A finished setup's file must not look like this one's result.
    std::error_code ec;if(pending.at(3)!="check")fs::remove(folder/"state.txt",ec);
    last_read=std::chrono::steady_clock::now();
    try{child=spawn_logged(command,log,"setup");}catch(const std::exception& e){state.error=e.what();python.clear();}
  }
  fs::path checkout,folder,log;std::string action="check";
  std::vector<std::string> python,pending;std::future<std::vector<std::string>> search;
  Child child{};bool following=false,cancelled=false;
  std::chrono::steady_clock::time_point last_read{},followed{};
};
}
