// Starts the local native port build through the launcher's Play path
// (xd::start_native, the code main.cpp's play_native calls), headless and for a
// fixed number of frames, then checks its exit status and the port's "options:"
// lines in Logs/native.log. Needs a port build (build/port/guest or guest-win) and
// an extracted disc; run it from the checkout with a scratch profile, never
// build/user:
//   native_launch_check PROFILE [GAME_DIR (extracted/GXXE01)] [FRAMES (300)]
#include "launch.hpp"
#include "game_setup.hpp"
#include <chrono>
#include <iostream>
#include <thread>
namespace fs=std::filesystem;
int main(int argc,char** argv) try {
  if(argc<2 || argc>4){std::cerr<<"usage: native_launch_check PROFILE [GAME_DIR] [FRAMES]\n";return 2;}
  const fs::path profile=fs::absolute(argv[1]);
  const fs::path game=fs::absolute(argc>2?fs::path(argv[2]):fs::path("extracted")/xd::setup::GameId);
  const std::string frames=argc>3?argv[3]:"300";
  auto native=xd::setup::find_native({},{});
  if(native.empty())throw std::runtime_error(std::string("No native port build in ")+xd::setup::NativeDevDir);
  if(!fs::is_regular_file(game/"sys/main.dol"))throw std::runtime_error("No extracted disc at "+game.string());
  auto settings=xd::Settings::load(profile);settings.backend_kind=1;settings.save(profile);
  auto log=profile/"Logs/native.log";fs::remove(log);
  setenv("XD_HEADLESS","1",1);
  const auto started=std::chrono::steady_clock::now();
  auto child=xd::start_native(native,profile,xd::Settings::load(profile),game,{"--frames",frames});
  bool success=false;
  while(!xd::child_ended(child,success)) {
    if(std::chrono::steady_clock::now()-started>std::chrono::minutes(10))throw std::runtime_error("The port did not exit within 10 minutes.");
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  const auto seconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count();
  std::ifstream f(log);std::string line;int options=0;
  while(std::getline(f,line))if(line.find("options:")!=std::string::npos){std::cout<<line<<'\n';++options;}
  std::cout<<"port: "<<native.string()<<"\nconfig: "<<(profile/"native/native.ini").string()<<"\nlog: "<<log.string()
           <<"\nexit: "<<(success?"0":"nonzero")<<" after "<<seconds<<" s\n";
  return success && options?0:1;
} catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
