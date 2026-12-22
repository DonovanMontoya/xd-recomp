#include "saves.hpp"
#include <cassert>
#include <iostream>
int main(){
 auto root=std::filesystem::temp_directory_path()/("xd-saves-test-"+std::to_string(getpid()));
 auto card=xd::Settings::card_path(root,0);std::filesystem::create_directories(card);
 {std::ofstream f(card/"GXXE01.gci");f<<"original";}
 assert(xd::backup_card(root,1).empty());auto backup=xd::backup_card(root,0);assert(!backup.empty());
 {std::ofstream f(card/"GXXE01.gci");f<<"changed";}
 // The stream closes before cleanup; Windows cannot remove an open file.
 xd::restore_card(root,0,backup);{std::ifstream f(card/"GXXE01.gci");std::string saved;f>>saved;assert(saved=="original");}
 assert(xd::save_backups(root,0).size()==2);
 for(int i=0;i<12;i++)xd::backup_card(root,0);assert(xd::save_backups(root,0).size()==10);
 assert(!std::filesystem::exists(xd::Settings::card_path(root,1)/"GXXE01.gci"));
 // Native cards: separate per slot, unchanged cards aren't copied again, restore backs up first.
 {
  auto one=xd::native_card_path(root,0),two=xd::native_card_path(root,1);
  assert(one==root/"native/MemoryCardA.USA.raw" && one!=two);
  auto put=[](const std::filesystem::path& p,const std::string& text){std::filesystem::create_directories(p.parent_path());std::ofstream f(p);f<<text;};
  auto get=[](const std::filesystem::path& p){std::ifstream f(p);std::string text;f>>text;return text;};
  assert(xd::backup_native_card(root,0).empty());put(one,"first");
  assert(xd::backup_native_card(root,0,true).empty());
  auto first=xd::backup_native_card(root,0);assert(!first.empty() && xd::backup_native_card(root,0).empty());
  put(one,"second");xd::restore_native_card(root,0,first);assert(get(one)=="first");
  assert(xd::native_backups(root,0).size()==2 && get(xd::native_backups(root,0)[0])=="second");
  for(int i=0;i<12;i++){put(one,"save"+std::to_string(i));xd::backup_native_card(root,0);}
  auto kept=xd::native_backups(root,0);assert(kept.size()==10 && get(kept[0])=="save11");
  // Restoring the oldest backup survives the pruning its own safety backup causes.
  put(one,"latest");xd::restore_native_card(root,0,kept[9]);assert(get(one)=="save2");
  bool rejected=false;try{xd::restore_native_card(root,1,kept[0]);}catch(const std::runtime_error&){rejected=true;}
  assert(rejected && !std::filesystem::exists(two));
 }
 xd::Settings s;s.option("SaveSlot")=2;s.option("TextSpeed")=2;s.option("Music")=34;s.save(root);
 auto loaded=xd::Settings::load(root);assert(loaded.option("SaveSlot")==2 && loaded.option("TextSpeed")==2 && loaded.option("Music")==34);
 xd::Ini ini(root/"Config/Dolphin.ini");assert(ini.get("Core","GCIFolderAPath","")==xd::Settings::card_path(root,2).string());
 s.option("SaveSlot")=0;s.save(root);xd::Ini reset(root/"Config/Dolphin.ini");assert(reset.get("Core","GCIFolderAPath","missing").empty());
 xd::queue_command(root/"control","command=save_state\npath=test.sav\n");assert(std::distance(std::filesystem::directory_iterator(root/"control/commands"),{})==1);
 std::filesystem::remove_all(root);std::cout<<"Save slots, retention, restoration backup, settings roundtrip, and atomic command queue passed.\n";
}
