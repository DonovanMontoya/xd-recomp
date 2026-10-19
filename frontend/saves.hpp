#pragma once
#include "settings.hpp"
#include <chrono>
#include <ctime>
namespace xd {
inline std::string stamp() {
  return std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(
    std::chrono::system_clock::now().time_since_epoch()).count());
}
inline std::string backup_label(const std::string& name) {
  try{std::time_t time=std::stoll(name)/1000000;auto* tm=std::localtime(&time);char out[64];
    if(tm && std::strftime(out,sizeof(out),"%b %d, %Y at %H:%M:%S",tm))return out;
  }catch(...){}return name;
}
inline std::vector<fs::path> save_backups(const fs::path& user,int slot) {
  auto root=user/"SaveBackups"/("slot-"+std::to_string(slot+1));std::vector<fs::path> paths;
  if(fs::is_directory(root))for(const auto& e:fs::directory_iterator(root))
    if(e.is_directory() && !e.path().filename().string().starts_with('.'))paths.push_back(e.path());
  std::sort(paths.begin(),paths.end(),std::greater<>());return paths;
}
inline fs::path backup_card(const fs::path& user,int slot,bool stable_only=false) {
  auto source=Settings::card_path(user,slot);if(!fs::is_directory(source))return {};
  auto root=user/"SaveBackups"/("slot-"+std::to_string(slot+1));fs::create_directories(root);
  auto id=stamp();auto temporary=root/(".pending-"+id),destination=root/id;
  fs::create_directory(temporary);int files=0;
  try {
    for(const auto& e:fs::directory_iterator(source)) {
      if(!e.is_regular_file() || e.is_symlink() || e.path().extension()!=".gci")continue;
      auto before=fs::last_write_time(e.path());
      if(stable_only && fs::file_time_type::clock::now()-before<std::chrono::seconds(2))continue;
      auto size=fs::file_size(e.path());
      fs::copy_file(e.path(),temporary/e.path().filename());
      if(fs::last_write_time(e.path())!=before || fs::file_size(e.path())!=size)
        throw std::runtime_error("Save changed during backup; try again after saving finishes.");
      ++files;
    }
    if(!files){fs::remove_all(temporary);return {};}
    fs::rename(temporary,destination);
    auto backups=save_backups(user,slot);
    for(std::size_t i=10;i<backups.size();++i)fs::remove_all(backups[i]);
    return destination;
  }catch(...){fs::remove_all(temporary);throw;}
}
inline void restore_card(const fs::path& user,int slot,const fs::path& selected) {
  auto backups=save_backups(user,slot);
  if(std::find(backups.begin(),backups.end(),selected)==backups.end())throw std::runtime_error("Select a backup for this slot.");
  // Stage first: retention pruning during backup must not delete the selection.
  auto stage=user/(".restore-"+stamp());fs::copy(selected,stage,fs::copy_options::recursive);
  try {
    backup_card(user,slot);auto target=Settings::card_path(user,slot);fs::create_directories(target);
    for(const auto& e:fs::directory_iterator(stage))if(e.is_regular_file() && e.path().extension()==".gci") {
      auto temporary=target/(e.path().filename().string()+".restore");
      fs::copy_file(e.path(),temporary,fs::copy_options::overwrite_existing);fs::rename(temporary,target/e.path().filename());
    }
    fs::remove_all(stage);
  }catch(...){fs::remove_all(stage);throw;}
}
inline void queue_command(const fs::path& control,const std::string& body) {
  fs::create_directories(control/"commands");auto id=stamp();auto tmp=control/(id+".tmp");
  std::ofstream f(tmp);f<<body;f.close();if(!f)throw std::runtime_error("Could not send the game command.");
  fs::rename(tmp,control/"commands"/(id+".txt"));
}
}
