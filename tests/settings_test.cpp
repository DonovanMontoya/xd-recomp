#include "settings.hpp"
#include "frontend_config.hpp"
#include <cassert>
#include <iostream>
int main() {
  auto root=std::filesystem::temp_directory_path()/("xd-settings-test-"+std::to_string(getpid()));
  std::filesystem::create_directories(root/"GameSettings");
  {std::ofstream f(root/"GameSettings/GXXE01.ini");f<<"[OnFrame_Disabled]\n$Allow Memory Card saving with Savestates\n[Video_Settings]\nSafeTextureCacheColorSamples = 128\nOther = True\n";}
  {std::ofstream f(root/"config.ini");f<<"[Video]\nresolution=640x528\nbackend=Vulkan\n[Input]\ncontroller1=SDL/0/Custom Controller\n[Netplay]\nnickname=ExistingPlayer\n";}
  {std::ofstream f(root/"xd-settings.ini");f<<"[Launcher]\nScale = broken\n";}
  auto s=xd::Settings::load(root);assert(s.scale==1);
  s.option("TextSpeed")=2;s.option("BattleSpeed")=1;s.option("ReduceShake")=1;s.option("Music")=35;s.framerate=1;s.widescreen=true;s.backend="Metal";s.scale=4;s.fullscreen=true;s.volume=37;s.speed=2;s.anisotropy=4;s.textures=true;
  s.save(root);s.save(root);
  auto t=xd::Settings::load(root);
  assert(t.framerate==1 && t.widescreen && t.backend=="Metal" && t.scale==4 && t.fullscreen && t.volume==37 && t.speed==2 && t.anisotropy==4 && t.textures);
  assert(t.option("TextSpeed")==2 && t.option("BattleSpeed")==1 && t.option("ReduceShake")==1 && t.option("Music")==35);
  auto upstream=moderngekko::frontend::LoadConfig(root,false);
  assert(upstream && upstream.dolphin_scale==4 && upstream.controllers[0]=="SDL/0/Custom Controller" && upstream.netplay_nickname=="ExistingPlayer");
  xd::Ini profile(root/"GameSettings/GXXE01.ini");
  assert(profile.get("Video_Settings","Other","")=="True");
  assert(profile.get("Video_Settings","SafeTextureCacheColorSamples","")=="0");
  std::ifstream f(root/"GameSettings/GXXE01.ini");std::string text((std::istreambuf_iterator<char>(f)),{});
  assert(text.find("$Allow Memory Card saving with Savestates")!=std::string::npos);
  xd::Ini gfx(root/"Config/GFX.ini");assert(gfx.get("Settings","AspectRatio","")=="1" && gfx.get("Settings","wideScreenHack","")=="False");assert(gfx.get("Enhancements","MaxAnisotropy","")=="4");
  xd::Ini main(root/"Config/Dolphin.ini");assert(main.get("Core","EmulationSpeed","")=="2.0");
  t.framerate=0;t.widescreen=false;t.textures=false;t.save(root);
  assert(xd::Settings::load(root).framerate==0);
  assert(!xd::Settings::load(root).widescreen);
  assert(!xd::Settings::load(root).textures);
  xd::Ini restored(root/"Config/GFX.ini");
  assert(restored.get("Settings","AspectRatio","")=="2" && restored.get("Settings","wideScreenHack","")=="False");
  assert(restored.get("Settings","HiresTextures","")=="False");
  assert(xd::Ini(root/"GameSettings/GXXE01.ini").get("Video_Settings","SafeTextureCacheColorSamples","")=="0");
  // Backend choice and native-only MSAA persist under [Launcher]; native.ini maps shared options.
  assert(t.backend_kind==1 && t.msaa==1);
  {
    auto n=xd::Settings::load(root);n.backend_kind=1;n.msaa=4;n.framerate=1;n.widescreen=true;n.fullscreen=false;n.scale=3;n.anisotropy=4;n.save(root);
    auto m=xd::Settings::load(root);
    assert(m.backend_kind==1 && m.msaa==4 && xd::Ini(root/"xd-settings.ini").get("Launcher","Backend","")=="Native");
    auto ini=xd::native_ini(m,"/games/GXXE01","/profile/native/MemoryCardA.USA.raw");
    for(auto line:{"fps60 = on\n","widescreen = on\n","fullscreen = off\n","msaa = 4\n","anisotropy = 16\n","internal_scale = 3\n","window = 1280x720\n","text_speed = fast\n","battle_speed = 1.5\n","volume = 37\n",
                   "disc = /games/GXXE01\n","card_a = /profile/native/MemoryCardA.USA.raw\n"})
      assert(ini.find(line)!=std::string::npos);
    m.widescreen=false;assert(xd::native_ini(m,"/d","/c").find("window")==std::string::npos);
    m.anisotropy=-1;assert(xd::native_ini(m,"/d","/c").find("anisotropy")==std::string::npos);
    m.anisotropy=0;assert(xd::native_ini(m,"/d","/c").find("anisotropy = 1\n")!=std::string::npos);
    bool rejected=false;try{xd::native_ini(m,"/d\nmsaa = 8","/c");}catch(const std::runtime_error&){rejected=true;}assert(rejected);
    {xd::Ini own(root/"xd-settings.ini");own.set("Launcher","NativeMsaa","3");own.save();}
    assert(xd::Settings::load(root).msaa==1);
    m.backend_kind=0;m.save(root);assert(xd::Settings::load(root).backend_kind==0);
  }
  // A pad section holding only dead zones leaves Dolphin without a device, so the
  // launcher manages it. A profile with a device is kept until the player opts in.
  auto controls=root/"controls";std::filesystem::create_directories(controls/"Config");
  {std::ofstream f(controls/"Config/GCPadNew.ini");f<<"[GCPad1]\nMain Stick/Dead Zone = 15\n";}
  assert(xd::Settings::load(controls).auto_controls);
  {std::ofstream f(controls/"Config/GCPadNew.ini");f<<"[GCPad1]\nDevice = SDL/0/Pad\nButtons/A = `Button A`\n";}
  auto custom=xd::Settings::load(controls);assert(!custom.auto_controls);
  custom.save(controls);assert(!xd::Settings::load(controls).auto_controls);
  custom.auto_controls=true;custom.save(controls);assert(xd::Settings::load(controls).auto_controls);
  xd::write_automatic_controls(controls,"",20);
  xd::Ini keyboard(controls/"Config/GCPadNew.ini");
  assert(!keyboard.get("GCPad1","Device","").empty() && keyboard.get("GCPad1","Buttons/A","")=="`X`");
  assert(keyboard.get("GCPad1","Main Stick/Dead Zone","")=="20" && keyboard.get("GCPad1","Rumble/Motor","").empty());
  xd::write_automatic_controls(controls,"SDL/0/Xbox Wireless Controller",15);
  xd::Ini both(controls/"Config/GCPadNew.ini");
  assert(both.get("GCPad1","Device","")=="SDL/0/Xbox Wireless Controller");
  auto a=both.get("GCPad1","Buttons/A","");
  assert(a.starts_with("`Button A` | `")&&a.ends_with(":X`"));
  assert(both.get("GCPad1","Buttons/Start","").starts_with("`Start` | `"));
  assert(xd::Settings::load(controls).option("DeadZone")==15);
  std::filesystem::remove_all(root);
  std::cout<<"Settings roundtrip, upstream parser, existing profiles and automatic controls verified.\n";
}
