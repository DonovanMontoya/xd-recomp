#include "settings.hpp"
#include "saves.hpp"
#include "game_setup.hpp"
#include "frontend_config.hpp"
#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>
#include <array>
#include <fstream>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <mutex>
#include <spawn.h>
#include <sys/wait.h>
extern char** environ;
namespace fs=std::filesystem;
struct Paths {fs::path runner,game,module,user,resources,disc,screenshot,control,recovery;int screenshot_scale=1, screenshot_page=0, width=1000, height=760;bool pointer_test=false;};
static void open_folder(const fs::path& p) {
  fs::create_directories(p);
  std::string url="file://"+p.string(); SDL_OpenURL(url.c_str());
}
static pid_t play(const Paths& p,const xd::Settings& s) {
  std::vector<std::string> args={p.runner.string(),"--game",p.game.string(),"--module",p.module.string(),"--user-dir",p.user.string(),"--graphics",s.backend,"--no-mods","--title","Pokemon XD"};
#ifdef __APPLE__
  const char* camera_name="xd-camera.dylib";
#else
  const char* camera_name="xd-camera.so";
#endif
  auto camera=p.runner.parent_path()/camera_name;
  if(!fs::is_regular_file(camera))throw std::runtime_error("Missing XD enhancement component. Run the settings updater again.");
  args.insert(args.end(),{"--mods",camera.string()});
  setenv("XD_WIDESCREEN",s.widescreen?"1":"0",1);
  setenv("XD_60FPS",s.framerate==1?"1":"0",1);
  // The companion page exchanges state and requests with the running game here.
  auto live=p.user/"Live";fs::create_directories(live);
  for(auto name:{"state.txt","request.txt","result.txt"})fs::remove(live/name);
  setenv("XD_LIVE_DIR",fs::absolute(live).c_str(),1);
  s.export_environment();
  if(!p.control.empty())args.insert(args.end(),{"--automation-dir",p.control.string()});
  if(!p.recovery.empty())args.insert(args.end(),{"--load-state",p.recovery.string()});
  std::vector<char*> argv;for(auto& a:args) argv.push_back(a.data());argv.push_back(nullptr);
  fs::create_directories(p.user/"Logs");
  posix_spawn_file_actions_t actions;posix_spawn_file_actions_init(&actions);
  auto log=(p.user/"Logs/runtime.log").string();
  posix_spawn_file_actions_addopen(&actions,STDOUT_FILENO,log.c_str(),O_WRONLY|O_CREAT|O_APPEND,0600);
  posix_spawn_file_actions_adddup2(&actions,STDOUT_FILENO,STDERR_FILENO);
  pid_t pid=0;int result=posix_spawn(&pid,p.runner.c_str(),&actions,nullptr,argv.data(),environ);
  posix_spawn_file_actions_destroy(&actions);
  if(result) throw std::runtime_error("Could not start the game: "+std::string(std::strerror(result)));
  return pid;
}
static std::vector<std::string> fields(const std::string& line) {
  std::vector<std::string> out;std::size_t start=0;
  for(std::size_t bar;(bar=line.find('|',start))!=std::string::npos;start=bar+1)out.push_back(line.substr(start,bar-start));
  out.push_back(line.substr(start));return out;
}
static int field_number(const std::vector<std::string>& f,std::size_t i) {
  try{return i<f.size()?std::stoi(f[i]):0;}catch(...){return 0;}
}
// Requests are consumed one at a time by the running game.
static bool send_request(const fs::path& live,const std::string& body,std::string& status) {
  if(fs::exists(live/"request.txt")){status="The game is still handling the previous request.";return false;}
  auto temporary=live/"request.tmp";{std::ofstream f(temporary,std::ios::trunc);f<<body;}
  fs::rename(temporary,live/"request.txt");status="Request sent to the game.";return true;
}
// Silver console surfaces, indigo navigation, and the pale blue of XD's menus.
static void hint(const char* text) {
  ImGui::PushStyleColor(ImGuiCol_Text,ImVec4(.34f,.39f,.49f,1));
  ImGui::TextWrapped("%s",text);ImGui::PopStyleColor();
}
static void heading(const char* title,const char* description) {
  ImGui::SetWindowFontScale(1.6f);ImGui::TextUnformatted(title);ImGui::SetWindowFontScale(1);
  hint(description);ImGui::Spacing();ImGui::Spacing();
}
static void field(const char* label) {
  ImGui::Spacing();ImGui::TextUnformatted(label);ImGui::SetNextItemWidth(-1);
}
static void theme() {
  auto& s=ImGui::GetStyle();s.WindowPadding={24,22};s.FramePadding={12,10};
  s.ItemSpacing={12,10};s.FrameRounding=7;s.ChildRounding=12;s.PopupRounding=8;
  s.WindowBorderSize=0;s.ChildBorderSize=0;s.PopupBorderSize=1;s.ScrollbarSize=11;
  s.Colors[ImGuiCol_Text]={.12f,.16f,.26f,1};
  s.Colors[ImGuiCol_TextDisabled]={.40f,.44f,.52f,1};
  s.Colors[ImGuiCol_WindowBg]={.89f,.91f,.95f,1};
  s.Colors[ImGuiCol_ChildBg]={.97f,.98f,1,1};
  s.Colors[ImGuiCol_PopupBg]={.98f,.99f,1,1};
  s.Colors[ImGuiCol_Border]={.72f,.76f,.84f,1};
  s.Colors[ImGuiCol_FrameBg]={.88f,.91f,.96f,1};
  s.Colors[ImGuiCol_FrameBgHovered]={.81f,.86f,.94f,1};
  s.Colors[ImGuiCol_FrameBgActive]={.75f,.81f,.92f,1};
  s.Colors[ImGuiCol_Button]={.81f,.85f,.92f,1};
  s.Colors[ImGuiCol_ButtonHovered]={.71f,.78f,.88f,1};
  s.Colors[ImGuiCol_ButtonActive]={.63f,.71f,.84f,1};
  s.Colors[ImGuiCol_CheckMark]={.21f,.27f,.54f,1};
  s.Colors[ImGuiCol_SliderGrab]={.27f,.35f,.65f,1};
  s.Colors[ImGuiCol_SliderGrabActive]={.17f,.25f,.55f,1};
  s.Colors[ImGuiCol_PlotHistogram]={.27f,.35f,.65f,1};
  s.Colors[ImGuiCol_Header]={.77f,.84f,.95f,1};
  s.Colors[ImGuiCol_HeaderHovered]={.69f,.78f,.92f,1};
  s.Colors[ImGuiCol_HeaderActive]={.61f,.72f,.89f,1};
  s.Colors[ImGuiCol_Separator]={.79f,.82f,.88f,1};
  s.Colors[ImGuiCol_ScrollbarBg]={.94f,.95f,.98f,1};
  s.Colors[ImGuiCol_ScrollbarGrab]={.70f,.75f,.84f,1};
  s.Colors[ImGuiCol_NavCursor]={.20f,.47f,.77f,1};
  s.Colors[ImGuiCol_TableHeaderBg]={.81f,.85f,.92f,1};
  s.Colors[ImGuiCol_TableRowBgAlt]={.93f,.95f,.99f,1};
  s.Colors[ImGuiCol_TableBorderLight]={.79f,.82f,.88f,1};
}
int main(int argc,char** argv) try {
  Paths p;
  for(int i=1;i<argc;i++) {
    std::string key=argv[i];
    if(key=="--version"){std::cout<<"XD Settings "<<xd::SettingsVersion<<"\n";return 0;}
    if(key=="--pointer-test"){p.pointer_test=true;continue;}
    if(i+1>=argc) throw std::runtime_error("Missing value for "+key);
    fs::path value=argv[++i];
    if(key=="--runner")p.runner=value;else if(key=="--game")p.game=value;
    else if(key=="--module")p.module=value;else if(key=="--user-dir")p.user=value;
    else if(key=="--resources")p.resources=value;else if(key=="--disc")p.disc=value;
    else if(key=="--screenshot")p.screenshot=value;
    else if(key=="--screenshot-page")p.screenshot_page=std::stoi(value.string());
    else if(key=="--width")p.width=std::stoi(value.string());
    else if(key=="--height")p.height=std::stoi(value.string());
    else if(key=="--screenshot-scale")p.screenshot_scale=std::stoi(value.string());
    else throw std::runtime_error("Unknown option: "+key);
  }
  if(p.pointer_test && p.screenshot.empty())throw std::runtime_error("--pointer-test requires --screenshot.");
  if(p.width<820 || p.height<680 || p.screenshot_page<0 || p.screenshot_page>10)
    throw std::runtime_error("Window must be at least 820 x 680 and page must be 0 through 10.");
  if(p.screenshot_scale<1 || p.screenshot_scale>3 || (p.screenshot_scale!=1 && p.screenshot.empty()))
    throw std::runtime_error("--screenshot-scale requires --screenshot and a scale from 1 to 3.");
  if(p.user.empty())throw std::runtime_error("A dedicated --user-dir is required.");
  // Packaged builds prepare the game in the profile; development builds pass it in.
  xd::setup::Layout layout{p.resources,p.user};
  const bool managed=layout.bundled();
  if(managed){if(p.game.empty())p.game=layout.game();if(p.module.empty())p.module=layout.module();}
  for(const auto& path:managed?std::vector<fs::path>{p.runner}:std::vector<fs::path>{p.runner,p.game/"sys/main.dol",p.module})
    if(!fs::is_regular_file(path))throw std::runtime_error("Missing game component: "+path.string());
  bool ready=!managed || (p.game==layout.game() && p.module==layout.module() ? layout.ready() : fs::is_regular_file(p.module));
  xd::setup::Job job;std::mutex picked_mutex;std::string picked;
  // After an update changes the recompiler, rebuild from the files already extracted.
  if(managed && !p.disc.empty()){ready=false;job.start(layout,p.disc);}
  else if(managed && !ready && fs::is_regular_file(layout.game()/"sys/main.dol"))job.start(layout,{});
  xd::Settings settings=xd::Settings::load(p.user);
#ifdef __APPLE__
  const char* backends[]={"Metal","OGL"};
#else
  const char* backends[]={"Vulkan","OGL"};
#endif
  if(settings.backend!=backends[0] && settings.backend!=backends[1])settings.backend=backends[0];
  if(!SDL_Init(SDL_INIT_VIDEO|SDL_INIT_GAMEPAD))throw std::runtime_error(SDL_GetError());
  float dpi=SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());if(dpi<1)dpi=1;
  auto* window=SDL_CreateWindow("Galeforce | Pokémon XD",static_cast<int>(p.width*dpi),static_cast<int>(p.height*dpi),SDL_WINDOW_RESIZABLE|SDL_WINDOW_HIGH_PIXEL_DENSITY);
  if(!window)throw std::runtime_error(SDL_GetError());
  SDL_SetWindowMinimumSize(window,static_cast<int>(820*dpi),static_cast<int>(680*dpi));
  // The dialog callback can run on another thread; it only hands over a path.
  std::pair<std::mutex*,std::string*> picked_target{&picked_mutex,&picked};
  auto choose_disc=[&] {
    static const SDL_DialogFileFilter filters[]={{"GameCube disc images","iso;rvz;gcm;ciso;gcz;wia;nfs"},{"All files","*"}};
    SDL_ShowOpenFileDialog([](void* data,const char* const* files,int) {
      auto* target=static_cast<std::pair<std::mutex*,std::string*>*>(data);
      if(files && files[0]){std::lock_guard lock(*target->first);*target->second=files[0];}
    },&picked_target,window,filters,2,nullptr,false);
  };
  auto* renderer=SDL_CreateRenderer(window,nullptr);
  if(!renderer)throw std::runtime_error(SDL_GetError());
  SDL_SetRenderVSync(renderer,1);
  // Offscreen captures exercise the same logical/pixel-size difference as Retina.
  SDL_Texture* capture=nullptr;
  if(!p.screenshot.empty() && p.screenshot_scale!=1) {
    int width=0,height=0;SDL_GetWindowSize(window,&width,&height);
    capture=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_RGBA8888,SDL_TEXTUREACCESS_TARGET,
                              width*p.screenshot_scale,height*p.screenshot_scale);
    if(!capture)throw std::runtime_error(SDL_GetError());
  }
  IMGUI_CHECKVERSION();ImGui::CreateContext();
  auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.ConfigFlags|=ImGuiConfigFlags_NavEnableKeyboard|ImGuiConfigFlags_NavEnableGamepad;
  ImGui::StyleColorsDark();theme();
  for(const auto& font:{p.runner.parent_path()/"Sys/Resources/XD_Settings.ttf",p.runner.parent_path().parent_path()/"Resources/Sys/Resources/XD_Settings.ttf"})
    if(fs::is_regular_file(font)){io.Fonts->AddFontFromFileTTF(font.c_str(),18.0f);break;}
  ImGui::GetStyle().ScaleAllSizes(dpi);ImGui::GetStyle().FontScaleDpi=dpi;
  ImGui_ImplSDL3_InitForSDLRenderer(window,renderer);ImGui_ImplSDLRenderer3_Init(renderer);
  bool quit=false,dirty=false;pid_t child=0;int frames=0;std::string status="Settings apply the next time you start the game.";
  std::vector<std::pair<std::string,std::string>> controllers;
  std::vector<SDL_Gamepad*> opened_gamepads;int capture_binding=-1;
  p.control=p.user/"Control"/xd::stamp();
  auto last_backup=SDL_GetTicks(),last_recovery=last_backup;
  int active_slot=settings.option("SaveSlot");std::string backup_choice;
  struct Binding {const char* key;std::array<char,256> value{};};
  std::vector<Binding> bindings;
  const fs::path pad_path=p.user/"Config/GCPadNew.ini";
  auto load_bindings=[&] {xd::Ini pad(pad_path);for(auto& b:bindings){auto v=pad.get("GCPad1",b.key,"");std::snprintf(b.value.data(),b.value.size(),"%s",v.c_str());}};
  auto backup_pad=[&] {if(fs::exists(pad_path))fs::copy_file(pad_path,pad_path.string()+".backup-"+xd::stamp());};
  for(auto key:{"Device","Buttons/A","Buttons/B","Buttons/X","Buttons/Y","Buttons/Z","Buttons/Start",
      "Triggers/L","Triggers/R","Triggers/L-Analog","Triggers/R-Analog","Main Stick/Up","Main Stick/Down",
      "Main Stick/Left","Main Stick/Right","C-Stick/Up","C-Stick/Down","C-Stick/Left","C-Stick/Right",
      "D-Pad/Up","D-Pad/Down","D-Pad/Left","D-Pad/Right","Rumble/Motor"}) {
    bindings.push_back(Binding{key});
  }
  load_bindings();
  std::string controller;int page=p.screenshot_page;
  auto refresh=[&] {
    for(auto* pad:opened_gamepads)SDL_CloseGamepad(pad);opened_gamepads.clear();
    controllers.clear();int count=0;auto* ids=SDL_GetJoysticks(&count);std::map<std::string,int> names;
    for(int i=0;i<count;i++)if(SDL_IsGamepad(ids[i])) {
      if(auto* pad=SDL_OpenGamepad(ids[i]))opened_gamepads.push_back(pad);
      const char* raw=SDL_GetGamepadNameForID(ids[i]);std::string name=raw?raw:"Controller";
      int index=names[name]++;controllers.push_back({name,"SDL/"+std::to_string(index)+"/"+name});
    }
    SDL_free(ids);
  };refresh();
  // Automatic controls follow whichever gamepad is connected when the game starts.
  auto prepare_controls=[&] {
    if(!settings.auto_controls)return;
    refresh();xd::write_automatic_controls(p.user,controllers.empty()?"":controllers.front().second,settings.option("DeadZone"));load_bindings();
  };
  auto launch=[&] {active_slot=settings.option("SaveSlot");prepare_controls();child=play(p,settings);last_backup=last_recovery=SDL_GetTicks();};
  auto use_custom_controls=[&] {
    settings.auto_controls=false;xd::Ini own(p.user/"xd-settings.ini");own.set("Launcher","Controls","Custom");own.save();
  };
  ImVec2 pointer_toggle{},pointer_save{};
  const fs::path live=p.user/"Live";
  xd::Ini live_state(fs::path{});std::vector<std::pair<int,std::string>> move_names;
  struct Edit {int slot=-1,nature=0,ivs[6]{},evs[6]{},moves[4]{};bool shiny=false,ability=false;} edit;
  while(!quit) {
    // SDL mouse events use window points. Rendering uses those same points,
    // with framebuffer density applied only by SDL_SetRenderScale.
    if(p.pointer_test && (frames==2 || frames==3 || frames==5 || frames==6)) {
      ImVec2 point=frames<5?pointer_toggle:pointer_save;
      SDL_Event motion{};motion.type=SDL_EVENT_MOUSE_MOTION;
      motion.motion.windowID=SDL_GetWindowID(window);motion.motion.x=point.x;motion.motion.y=point.y;
      SDL_PushEvent(&motion);
      SDL_Event button{};button.type=(frames==2 || frames==5)?SDL_EVENT_MOUSE_BUTTON_DOWN:SDL_EVENT_MOUSE_BUTTON_UP;
      button.button.windowID=SDL_GetWindowID(window);button.button.button=SDL_BUTTON_LEFT;
      button.button.down=frames==2 || frames==5;button.button.x=point.x;button.button.y=point.y;
      SDL_PushEvent(&button);
    }
    SDL_Event event;while(SDL_PollEvent(&event)) {
      if(capture_binding>=0) {
        std::string expression;
        if(event.type==SDL_EVENT_KEY_DOWN && !event.key.repeat) {
          if(event.key.key==SDLK_ESCAPE){capture_binding=-1;continue;}
          expression=SDL_GetKeyName(event.key.key);
#ifdef __APPLE__
          if(expression=="Up" || expression=="Down" || expression=="Left" || expression=="Right")expression+=" Arrow";
#endif
          if(expression=="Left Shift" || expression=="Right Shift")expression="Shift";
          if(expression=="Left Ctrl" || expression=="Right Ctrl")expression="Ctrl";
        } else if(event.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
          const std::map<int,const char*> names={{SDL_GAMEPAD_BUTTON_SOUTH,"Button A"},{SDL_GAMEPAD_BUTTON_EAST,"Button B"},
            {SDL_GAMEPAD_BUTTON_WEST,"Button X"},{SDL_GAMEPAD_BUTTON_NORTH,"Button Y"},{SDL_GAMEPAD_BUTTON_START,"Start"},
            {SDL_GAMEPAD_BUTTON_BACK,"Back"},{SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,"Shoulder L"},{SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,"Shoulder R"},
            {SDL_GAMEPAD_BUTTON_DPAD_UP,"Pad N"},{SDL_GAMEPAD_BUTTON_DPAD_DOWN,"Pad S"},{SDL_GAMEPAD_BUTTON_DPAD_LEFT,"Pad W"},{SDL_GAMEPAD_BUTTON_DPAD_RIGHT,"Pad E"}};
          if(auto it=names.find(event.gbutton.button);it!=names.end())expression=it->second;
        } else if(event.type==SDL_EVENT_GAMEPAD_AXIS_MOTION && std::abs((int)event.gaxis.value)>22000) {
          switch(event.gaxis.axis){case SDL_GAMEPAD_AXIS_LEFTX:expression=event.gaxis.value>0?"Left X+":"Left X-";break;
            case SDL_GAMEPAD_AXIS_LEFTY:expression=event.gaxis.value<0?"Left Y+":"Left Y-";break;
            case SDL_GAMEPAD_AXIS_RIGHTX:expression=event.gaxis.value>0?"Right X+":"Right X-";break;
            case SDL_GAMEPAD_AXIS_RIGHTY:expression=event.gaxis.value<0?"Right Y+":"Right Y-";break;
            case SDL_GAMEPAD_AXIS_LEFT_TRIGGER:expression="Trigger L";break;case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER:expression="Trigger R";break;}
        }
        if(!expression.empty()){std::snprintf(bindings[capture_binding].value.data(),256,"`%s`",expression.c_str());capture_binding=-1;status="Input captured. Apply custom bindings to save it.";continue;}
      }
      if(event.type==SDL_EVENT_DROP_FILE && managed && event.drop.data){std::lock_guard lock(picked_mutex);picked=event.drop.data;}
      ImGui_ImplSDL3_ProcessEvent(&event);if(event.type==SDL_EVENT_QUIT){if(child)status="Close the game window before closing settings.";else quit=true;}}
    auto setup=job.status();
    if(managed) {
      std::string disc;{std::lock_guard lock(picked_mutex);disc.swap(picked);}
      if(!disc.empty() && !setup.running && !child){ready=false;job.start(layout,disc);setup=job.status();}
      if(setup.done && !ready){ready=true;page=0;status="Your game is ready. Adjust any settings, then choose Save & play.";}
    }
    if(child) {int code=0;pid_t ended=waitpid(child,&code,WNOHANG);if(ended==child) {
      if(settings.option("BackupMinutes")>0)try{xd::backup_card(p.user,active_slot);}catch(const std::exception& e){std::cerr<<e.what()<<'\n';}
      child=0;status=WIFEXITED(code)&&WEXITSTATUS(code)==0?"Game closed. Ready to play again.":"The game stopped unexpectedly. Open the log folder for details.";}}
    if(child)try {
      auto now=SDL_GetTicks();auto interval=settings.option("BackupMinutes");
      if(interval>0 && now-last_backup>=static_cast<Uint64>(interval)*60000){xd::backup_card(p.user,active_slot,true);last_backup=now;}
      auto recovery_minutes=settings.option("RecoveryMinutes");
      if(recovery_minutes>0 && now-last_recovery>=static_cast<Uint64>(recovery_minutes)*60000) {
        auto state=xd::Ini(p.control/"status.txt").get("","state","");
        if(state=="running") {
          auto path=p.user/"Recovery"/("slot-"+std::to_string(active_slot+1)+".sav");fs::create_directories(path.parent_path());
          xd::queue_command(p.control,"command=save_state\npath="+fs::absolute(path).string()+"\n");last_recovery=now;
        }
      }
    }catch(const std::exception& e){status=e.what();last_backup=last_recovery=SDL_GetTicks();}
    // Offscreen captures can render a saved companion state without a game.
    const bool live_view=child || (!p.screenshot.empty() && fs::is_regular_file(live/"state.txt"));
    if(live_view && frames%15==0)try {
      live_state=xd::Ini(live/"state.txt");
      if(move_names.empty() && fs::is_regular_file(live/"moves.txt")) {
        std::ifstream f(live/"moves.txt");std::string line;
        while(std::getline(f,line))if(auto eq=line.find('=');eq!=std::string::npos && line[0]!='[')try{move_names.push_back({std::stoi(line.substr(0,eq)),line.substr(eq+1)});}catch(...){}
        std::sort(move_names.begin(),move_names.end(),[](auto& a,auto& b){return a.second<b.second;});
      }
      if(fs::is_regular_file(live/"result.txt")){std::ifstream f(live/"result.txt");std::getline(f,status);fs::remove(live/"result.txt");}
    }catch(const std::exception&){}
    ImGui_ImplSDLRenderer3_NewFrame();ImGui_ImplSDL3_NewFrame();
    if(capture)io.DisplayFramebufferScale=ImVec2(p.screenshot_scale,p.screenshot_scale);
    ImGui::NewFrame();
    auto* viewport=ImGui::GetMainViewport();ImGui::SetNextWindowPos(viewport->WorkPos);ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::Begin("XD",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings);
    auto start=ImGui::GetCursorScreenPos();
    // The XD monogram is drawn locally; no extracted game assets are needed.
    auto* draw=ImGui::GetWindowDrawList();
    draw->AddRectFilled(start,ImVec2(start.x+62*dpi,start.y+62*dpi),IM_COL32(48,55,109,255),14*dpi);
    draw->AddCircle(ImVec2(start.x+51*dpi,start.y+12*dpi),5*dpi,IM_COL32(139,213,239,255),16,2*dpi);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX()+10*dpi);ImGui::SetCursorPosY(ImGui::GetCursorPosY()+13*dpi);
    ImGui::PushStyleColor(ImGuiCol_Text,ImVec4(1,1,1,1));ImGui::SetWindowFontScale(1.5f);ImGui::TextUnformatted("XD");ImGui::SetWindowFontScale(1);ImGui::PopStyleColor();
    ImGui::SetCursorScreenPos(ImVec2(start.x+80*dpi,start.y+3*dpi));
    ImGui::SetWindowFontScale(1.65f);ImGui::TextUnformatted("Galeforce");ImGui::SetWindowFontScale(1);
    ImGui::SetCursorPosX(104*dpi);hint((std::string("Pokémon XD: Gale of Darkness  /  ")+xd::SettingsVersion).c_str());
    ImGui::SetCursorScreenPos(ImVec2(start.x,start.y+83*dpi));
    if(managed && !ready) {
      ImGui::BeginChild("setup",ImVec2(0,ImGui::GetContentRegionAvail().y-70*dpi),ImGuiChildFlags_AlwaysUseWindowPadding);
      heading("Set up your game","Galeforce prepares your own copy of Pokémon XD: Gale of Darkness on this computer. Nothing is uploaded and no game files are downloaded.");
      const bool have_game=fs::is_regular_file(layout.game()/"sys/main.dol");
      if(setup.running || setup.failed) {
        const char* steps[]={"Check your disc","Extract game files","Translate game code","Build native code"};
        auto* list=ImGui::GetWindowDrawList();
        for(int i=0;i<4;i++) {
          bool finished=i+1<setup.index,current=i+1==setup.index;
          auto pos=ImGui::GetCursorScreenPos();float radius=7*dpi;
          ImVec2 centre(pos.x+radius+2*dpi,pos.y+ImGui::GetTextLineHeight()/2);
          if(finished)list->AddCircleFilled(centre,radius,IM_COL32(41,122,77,255));
          else if(current)list->AddCircle(centre,radius,setup.failed?IM_COL32(178,46,46,255):IM_COL32(51,69,135,255),0,2.5f*dpi);
          else list->AddCircle(centre,radius,IM_COL32(150,158,172,255),0,1.5f*dpi);
          ImGui::SetCursorScreenPos(ImVec2(pos.x+radius*2+14*dpi,pos.y));
          ImGui::PushStyleColor(ImGuiCol_Text,current || finished?ImVec4(.12f,.16f,.26f,1):ImVec4(.48f,.52f,.60f,1));
          ImGui::TextUnformatted(steps[i]);ImGui::PopStyleColor();
        }
        ImGui::Spacing();
      }
      if(setup.running) {
        ImGui::ProgressBar(setup.progress<0?-1.0f*static_cast<float>(ImGui::GetTime()):static_cast<float>(setup.progress),ImVec2(-1,10*dpi),"");
        hint(setup.index==4?"Building native code for your computer. This takes a few minutes the first time; keep this window open.":"Keep this window open.");
        ImGui::Spacing();if(ImGui::Button("Cancel"))job.cancel();
      } else {
        if(setup.failed){ImGui::PushStyleColor(ImGuiCol_Text,ImVec4(.70f,.18f,.18f,1));ImGui::TextWrapped("%s",setup.error.c_str());ImGui::PopStyleColor();ImGui::Spacing();}
        ImGui::PushStyleColor(ImGuiCol_Button,ImVec4(.20f,.27f,.53f,1));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered,ImVec4(.28f,.36f,.66f,1));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive,ImVec4(.15f,.20f,.43f,1));
        ImGui::PushStyleColor(ImGuiCol_Text,ImVec4(1,1,1,1));
        if(ImGui::Button("Choose disc image...",ImVec2(220*dpi,42*dpi)))choose_disc();
        ImGui::PopStyleColor(4);
        if(have_game){ImGui::SameLine();if(ImGui::Button("Try again with current files",ImVec2(260*dpi,42*dpi)))job.start(layout,{});}
        hint("Select an .iso, .rvz or .gcm image of the USA release (GXXE01), or drop it onto this window. Galeforce extracts it and builds native code for your computer, which takes a few minutes the first time.");
      }
      if((setup.running || setup.failed) && ImGui::CollapsingHeader("Details")) {
        ImGui::BeginChild("setup-log",ImVec2(0,200*dpi),ImGuiChildFlags_Borders);
        for(const auto& line:job.log())ImGui::TextUnformatted(line.c_str());
        if(ImGui::GetScrollY()>=ImGui::GetScrollMaxY())ImGui::SetScrollHereY(1);
        ImGui::EndChild();
      }
      ImGui::EndChild();ImGui::Spacing();
      if(ImGui::Button("Logs",ImVec2(90*dpi,42*dpi)))open_folder(p.user/"Logs");
    } else {
    const float body_height=ImGui::GetContentRegionAvail().y-108*dpi;
    ImGui::PushStyleColor(ImGuiCol_ChildBg,ImVec4(.18f,.21f,.40f,1));
    ImGui::BeginChild("navigation",ImVec2(190*dpi,body_height),ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleColor();
    ImGui::PushStyleColor(ImGuiCol_Text,ImVec4(.87f,.91f,.98f,1));
    ImGui::PushStyleColor(ImGuiCol_Header,ImVec4(.34f,.40f,.64f,1));
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered,ImVec4(.28f,.34f,.56f,1));
    ImGui::PushStyleColor(ImGuiCol_HeaderActive,ImVec4(.39f,.46f,.69f,1));
    const char* pages[]={"Display","Performance","Audio","Controls","Game","Camera","Accessibility","Saves","Cheats","Companion","Game files"};
    for(int i=0;i<(managed?11:10);i++) {
      if(ImGui::Selectable(pages[i],page==i,0,ImVec2(0,26*dpi)))page=i;
    }
    if(body_height>570*dpi) {
    ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY(),body_height-134*dpi));
    ImGui::Separator();ImGui::Spacing();
    ImGui::TextUnformatted(settings.widescreen?"16:9 widescreen":"4:3 original");
    ImGui::Text("%dx resolution",settings.scale);
    ImGui::TextUnformatted(settings.framerate?"60 FPS preview":"Original frame rate");
    }
    ImGui::PopStyleColor(4);ImGui::EndChild();ImGui::SameLine();
    // Settings apply at launch; only the companion page works while the game runs.
    ImGui::BeginDisabled(child!=0 && page!=9);
    ImGui::BeginChild("settings",ImVec2(0,body_height),ImGuiChildFlags_AlwaysUseWindowPadding);
    if(page==0) {
      heading("Display","Make Orre look its best on your screen.");
      field("Renderer");
      if(ImGui::BeginCombo("##renderer",settings.backend=="OGL"?"OpenGL":settings.backend.c_str())) {
        for(auto* backend:backends)if(ImGui::Selectable(backend,settings.backend==backend)){settings.backend=backend;dirty=true;}
        ImGui::EndCombo();
      }
#ifdef __APPLE__
      hint("Metal is recommended for Mac.");
#else
      hint("Vulkan is recommended with a hardware graphics driver.");
#endif
      field("Screen format");int aspect=settings.widescreen?1:0;
      const char* aspects[]={"Original  /  4:3","Widescreen  /  16:9 preview"};
      if(ImGui::Combo("##aspect",&aspect,aspects,2)){settings.widescreen=aspect==1;dirty=true;}
      hint(settings.widescreen?"Wider camera, proportional UI. Some scenes still need verification.":"The game's original camera and screen proportions.");
      field("Render resolution");
      const char* scales[]={"1x  /  Original","2x  /  1280 x 1056","3x  /  1920 x 1584","4x  /  2560 x 2112","5x  /  3200 x 2640","6x  /  3840 x 3168"};
      int scale=settings.scale-1;
      if(ImGui::Combo("##resolution",&scale,scales,6)){settings.scale=scale+1;dirty=true;}
      hint("Sharpens 3D graphics. Higher values use more GPU power.");
      ImGui::Spacing();dirty|=ImGui::Checkbox("Start in fullscreen",&settings.fullscreen);
      auto toggle_min=ImGui::GetItemRectMin(),toggle_max=ImGui::GetItemRectMax();
      pointer_toggle={(toggle_min.x+toggle_max.x)/2,(toggle_min.y+toggle_max.y)/2};
    }
    if(page==0) {
      field("Game UI size (preview)");dirty|=ImGui::SliderInt("##uiscale",&settings.option("UiScale"),80,120,"%d%%");
      const char* positions[]={"Centered","Near screen edges (widescreen preview)"};
      field("HUD placement");dirty|=ImGui::Combo("##uiedges",&settings.option("UiEdges"),positions,2);
      hint("Scales the original game interface. Larger sizes can clip some menus.");
    }
    if(page==1) {
      heading("Performance","Smoother motion. Your preferred balance of detail and speed.");
      field("Frame rate");
      const char* rates[]={"Original  /  Game controlled","60 FPS  /  Preview"};
      dirty|=ImGui::Combo("##framerate",&settings.framerate,rates,2);
      hint(settings.framerate?"Uses XD's 60 Hz scheduler. Preview: some effects and scenes may have timing issues.":"Preserves the game's original limits, including its 60 FPS scenes.");
      field("Texture filtering");
      const char* filters[]={"Game default","1x","2x","4x","8x","16x"};int filter=settings.anisotropy+1;
      if(ImGui::Combo("##filter",&filter,filters,6)){settings.anisotropy=filter-1;dirty=true;}
      hint("Keeps distant floors and angled surfaces clearer.");
      ImGui::Spacing();dirty|=ImGui::Checkbox("VSync",&settings.vsync);
      hint("Reduces screen tearing. Turn off to compare performance.");
      dirty|=ImGui::Checkbox("Show FPS in game window title",&settings.fps);

    }
      if(page==2) {
        heading("Audio","Set the volume for your next session.");
        ImGui::Spacing();ImGui::SetNextItemWidth(300*dpi);dirty|=ImGui::SliderInt("Volume",&settings.volume,0,100,"%d%%");
        for(auto key:{"Music","Effects","Cries"}) {field(key);dirty|=ImGui::SliderInt((std::string("##")+key).c_str(),&settings.option(key),0,100,"%d%%");}
        hint("Music and effects use separate game mixer hooks. Cries are recognized when XD looks up a Pokémon voice; preview.");
      }
      if(page==3) {
        heading("Controls","Play with a keyboard or connect your favorite gamepad.");
        ImGui::Spacing();
        if(ImGui::Checkbox("Set up controls automatically",&settings.auto_controls)) {
          if(settings.auto_controls)backup_pad();
          dirty=true;
        }
        hint(settings.auto_controls?"Each time you play, the keyboard and the first connected gamepad both control player 1.":"Your custom controller profile is used as saved.");
        ImGui::Spacing();ImGui::TextUnformatted("Keyboard");
        ImGui::TextWrapped("A: X    B: Z    Start: Return\nMove: Arrow keys    X: C    Y: S");
        hint("Automatic controls use these keys. Gamepads use the standard GameCube layout.");
        ImGui::Separator();ImGui::TextUnformatted("Gamepad");
        if(ImGui::Button("Refresh connected controllers"))refresh();
        field("Controller");
        if(ImGui::BeginCombo("##controller",controller.empty()?"Select a gamepad":controller.c_str())) {
          for(const auto& [name,device]:controllers)if(ImGui::Selectable(name.c_str(),controller==device))controller=device;
          ImGui::EndCombo();
        }
        ImGui::BeginDisabled(controller.empty());
        if(ImGui::Button("Use gamepad profile"))try {
          backup_pad();
          std::string error;if(!moderngekko::frontend::GenerateControllerConfig(p.user,controller,&error))throw std::runtime_error(error);
          load_bindings();use_custom_controls();
          status="Gamepad profile saved. Previous bindings were backed up.";
        }catch(const std::exception& e){status=e.what();}
        ImGui::EndDisabled();hint("Maps only the selected gamepad, turns off automatic controls, and backs up the previous profile.");
        field("Stick dead zone");dirty|=ImGui::SliderInt("##deadzone",&settings.option("DeadZone"),0,50,"%d%%");
        const char* prompts[]={"GameCube","Xbox","PlayStation"};field("Button guide");
        dirty|=ImGui::Combo("##prompts",&settings.option("PromptStyle"),prompts,3);
        hint(settings.option("PromptStyle")==1?"GameCube A/B/X/Y: Xbox A/B/X/Y. Start: Menu. Z: right bumper.":settings.option("PromptStyle")==2?"GameCube A/B/X/Y: Cross/Circle/Square/Triangle. Start: Options. Z: R1.":"A confirms, B cancels, X/Y open secondary actions. Z is the shoulder button.");
        if(ImGui::CollapsingHeader("Remap controller 1")) {
          if(ImGui::Button("Load keyboard defaults")) {
#ifdef __APPLE__
            const char* device="Quartz/0/Keyboard & Mouse";const char* suffix=" Arrow";
#else
            const char* device="XInput2/0/Virtual core pointer";const char* suffix="";
#endif
            std::map<std::string,std::string> defaults={{"Device",device},{"Buttons/A","`X`"},{"Buttons/B","`Z`"},{"Buttons/X","`C`"},{"Buttons/Y","`S`"},{"Buttons/Z","`D`"},{"Buttons/Start","`Return`"},
              {"Triggers/L","`Q`"},{"Triggers/R","`W`"},{"Triggers/L-Analog","`Q`"},{"Triggers/R-Analog","`W`"},
              {"C-Stick/Up","`I`"},{"C-Stick/Down","`K`"},{"C-Stick/Left","`J`"},{"C-Stick/Right","`L`"},
              {"D-Pad/Up","`T`"},{"D-Pad/Down","`G`"},{"D-Pad/Left","`F`"},{"D-Pad/Right","`H`"}};
            for(auto key:{"Up","Down","Left","Right"})defaults[std::string("Main Stick/")+key]="`"+std::string(key)+suffix+"`";
            for(auto& b:bindings)std::snprintf(b.value.data(),256,"%s",defaults[b.key].c_str());
            status="Keyboard defaults loaded. Apply custom bindings to save them.";
          }

          hint("Edit runtime input expressions, for example `Button A`, `Left X+`, or `Trigger L`. Keyboard bindings use the selected keyboard device. Empty disables a binding.");
          for(std::size_t i=0;i<bindings.size();++i){auto& b=bindings[i];ImGui::PushID(static_cast<int>(i));field(b.key);
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x-100*dpi);
            ImGui::InputText("##binding",b.value.data(),b.value.size());
            if(i>0){ImGui::SameLine();if(ImGui::Button(capture_binding==(int)i?"Listening":"Record",ImVec2(88*dpi,0))){capture_binding=i;status="Press a key, gamepad button, or move a stick. Escape cancels.";}}
            ImGui::PopID();}
          if(ImGui::Button("Apply custom bindings"))try {
            if(bindings.front().value[0]==0)throw std::runtime_error("Select a gamepad profile or load keyboard defaults before applying bindings.");
            backup_pad();xd::Ini pad(pad_path);for(const auto& b:bindings)pad.set("GCPad1",b.key,b.value.data());
            pad.set("GCPad1","Main Stick/Dead Zone",std::to_string(settings.option("DeadZone")));
            pad.set("GCPad1","C-Stick/Dead Zone",std::to_string(settings.option("DeadZone")));pad.save();use_custom_controls();status="Controller 1 bindings saved; previous profile backed up.";
          }catch(const std::exception& e){status=e.what();}
        }

      }
      if(page==4) {
        heading("Game","A few extras for the journey through Orre.");
        const char* battle_speeds[]={"Original","1.5x animation speed (preview)","2x animation speed (preview)"};
        field("Battle animations");dirty|=ImGui::Combo("##battlespeed",&settings.option("BattleSpeed"),battle_speeds,3);
        hint("Speeds up move sequences, model/camera animation, and battle waits. Music and menu timing stay at normal speed.");
        const char* text_speeds[]={"Original","Fast","Instant reveal"};field("Dialogue speed");
        dirty|=ImGui::Combo("##textspeed",&settings.option("TextSpeed"),text_speeds,3);
        auto toggle_option=[&](const char* label,const char* key){bool value=settings.option(key)!=0;if(ImGui::Checkbox(label,&value)){settings.option(key)=value;dirty=true;}};
        toggle_option("Quick startup logos","SkipLogos");hint("Shortens logo animation/waits while keeping resource initialization.");
        ImGui::Spacing();ImGui::SeparatorText("Snagging and purification");
        const char* catch_rates[]={"Original","2x catch value","4x catch value","Guaranteed"};field("Catch and snag rate");
        dirty|=ImGui::Combo("##catchrate",&settings.option("CatchRate"),catch_rates,4);
        hint("Multiplies the catch value used by every Poké Ball throw, including snags. The Master Ball is unchanged.");
        toggle_option("Snag retry: enemy Shadow Pokémon hold on at 1 HP","SnagRetry");
        hint("While you still have a Poké Ball, attacks leave an unsnagged Shadow Pokémon at 1 HP instead of knocking it out, so it cannot be lost to Miror B.");
        const char* purify_speeds[]={"Original","2x heart gauge reduction","4x heart gauge reduction","Open the gauge on the next reduction"};field("Purification speed");
        dirty|=ImGui::Combo("##purify",&settings.option("PurifySpeed"),purify_speeds,4);
        hint("Applies to battling, walking, the Call command, scents, and the Purify Chamber. Purification still finishes at the Relic Stone.");
        toggle_option("Let HM moves be forgotten","HmForget");
        hint("Removes the HM block when learning a new move, at level-up in battle, and at the Move Deleter.");
        if(ImGui::CollapsingHeader("Fast-forward and texture packs")) {
        ImGui::Spacing();const char* speeds[]={"Normal","1.5x","2x"};ImGui::SetNextItemWidth(260*dpi);
        dirty|=ImGui::Combo("Game speed",&settings.speed,speeds,3);
        hint("Fast-forward speeds up the whole game, including audio. It does not raise the game's animation frame rate.");
        dirty|=ImGui::Checkbox("Load replacement textures",&settings.textures);
        hint("Requires a compatible texture pack in the game texture folder. No pack is included.");
        if(ImGui::Button("Open texture folder"))open_folder(p.user/"Load/Textures/GXXE01");
        }



      }

    auto option_toggle=[&](const char* label,const char* key){bool value=settings.option(key)!=0;if(ImGui::Checkbox(label,&value)){settings.option(key)=value;dirty=true;}};
    if(page==5) {
      heading("Camera","Adjust your view of Orre.");
      field("Camera distance (field preview)");dirty|=ImGui::SliderInt("##distance",&settings.option("CameraDistance"),75,150,"%d%%");
      field("Camera control sensitivity");dirty|=ImGui::SliderInt("##sensitivity",&settings.option("CameraSensitivity"),25,200,"%d%%");
      option_toggle("Free camera in field scenes (preview)","FreeCamera");
      hint("Uses XD's debug camera. Left stick moves; right stick looks. Hold Y for vertical movement; R changes FOV; L slows movement. Player movement pauses. Battles and scripted cameras keep game control. Revert this option and restart to restore the normal camera.");
    }
    if(page==6) {
      heading("Accessibility","Reduce visual intensity and improve readability.");
      option_toggle("Reduce bright screen filters","ReduceFlashes");
      hint("Dims bright filter overlays. It does not remove every flashing effect.");
      option_toggle("Disable move camera shake","ReduceShake");
      option_toggle("High contrast dialogue","HighContrast");
      hint("Draws dialogue glyphs in white with the original shadow. Colored dialogue text also becomes white.");
    }
    if(page==7) {
      heading("Saves","Separate journeys, backups, and optional recovery snapshots.");
      const char* slots[]={"Slot 1 / Existing memory card","Slot 2","Slot 3","Slot 4","Slot 5"};field("Save slot");
      if(ImGui::Combo("##slot",&settings.option("SaveSlot"),slots,5)){dirty=true;backup_choice.clear();}
      hint("Slots 2–5 start empty. Each has a separate memory card. Choose Continue in game to load that slot.");
      field("Automatic save backup interval");dirty|=ImGui::SliderInt("##backup",&settings.option("BackupMinutes"),0,30,"%d min (0 = off)");
      hint("Keeps the last 10 backups per slot, including after the game closes. Backups contain progress already saved in game.");
      if(ImGui::Button("Back up selected slot"))try{status=xd::backup_card(p.user,settings.option("SaveSlot")).empty()?"No ordinary save exists in this slot yet.":"Save backup created.";}catch(const std::exception& e){status=e.what();}
      auto backups=xd::save_backups(p.user,settings.option("SaveSlot"));field("Restore ordinary save backup");
      if(ImGui::BeginCombo("##backups",backup_choice.empty()?"Choose a backup":xd::backup_label(backup_choice).c_str())){
        for(const auto& b:backups)if(ImGui::Selectable((xd::backup_label(b.filename().string())+"##"+b.filename().string()).c_str()))backup_choice=b.filename().string();ImGui::EndCombo();
      }
      ImGui::BeginDisabled(backup_choice.empty());if(ImGui::Button("Restore selected backup"))try{
        auto root=p.user/"SaveBackups"/("slot-"+std::to_string(settings.option("SaveSlot")+1));
        xd::restore_card(p.user,settings.option("SaveSlot"),root/backup_choice);status="Backup restored. Previous save backed up first.";
      }catch(const std::exception& e){status=e.what();}ImGui::EndDisabled();
      field("Recovery snapshot interval (preview)");dirty|=ImGui::SliderInt("##recovery",&settings.option("RecoveryMinutes"),0,30,"%d min (0 = off)");
      hint("Snapshots save running game memory separately. They are build-specific and do not rewind saves already written to the memory card. Ordinary in-game saving is recommended.");
      auto recovery=p.user/"Recovery"/("slot-"+std::to_string(settings.option("SaveSlot")+1)+".sav");
      ImGui::BeginDisabled(!fs::is_regular_file(recovery));if(ImGui::Button("Launch recovery snapshot"))try{
        settings.save(p.user);dirty=false;p.recovery=recovery;launch();p.recovery.clear();status="Recovery launched. Ordinary memory-card saves are unchanged.";
      }catch(const std::exception& e){p.recovery.clear();status=e.what();}ImGui::EndDisabled();
      if(ImGui::Button("Open save folders"))open_folder(p.user);
    }
    if(page==8) {
      heading("Cheats","Optional changes to items, progress, and exploration.");
      hint("Back up your save before using cheats. Changes made while playing are kept only when you save in game.");
      if(ImGui::Button("Back up selected slot now"))try{status=xd::backup_card(p.user,settings.option("SaveSlot")).empty()?"No ordinary save exists in this slot yet.":"Save backup created.";}catch(const std::exception& e){status=e.what();}
      ImGui::SeparatorText("Progress");
      const char* exp_rates[]={"Original","2x","4x","8x"};field("EXP multiplier");
      dirty|=ImGui::Combo("##exprate",&settings.option("ExpRate"),exp_rates,4);
      hint("Shadow Pokémon store the boosted EXP until they are purified, as normal.");
      option_toggle("Shared EXP: every healthy party member gets a full share","ExpShare");
      ImGui::SeparatorText("Items and money");
      option_toggle("Infinite items: using an item does not consume it","InfiniteItems");
      hint("Covers Poké Balls and items used in battle, items and TMs used from the bag, and scents. Selling, tossing, depositing, and giving held items work normally.");
      option_toggle("Money and Poké Coupons never decrease","KeepMoney");
      hint("Use the Companion page while playing to set both to 9,999,999.");
      ImGui::SeparatorText("Exploration");
      option_toggle("No Poké Spot encounters","NoSpotEncounters");
      hint("Wild Pokémon stop appearing at Poké Spots. A Pokémon already waiting there stays until you battle it.");
      option_toggle("Allow walking through walls (preview)","WalkThroughWalls");
      hint("Adds a switch to the Companion page. Leaving walkable ground can drop you below the map, so switch it off before saving and use it briefly.");
    }
    if(page==9) {
      heading("Companion","Live battle details, Shadow Pokémon, and your party.");
      if(!live_view)hint("Start the game to use this page. It updates while you play.");
      else if(live_state.get("Game","ready","0")!="1")hint("Load a save to see your party and Shadow Pokémon.");
      else {
        bool battle=live_state.get("Game","battle","0")=="1";
        ImGui::Text("Money: %s    Poké Coupons: %s",live_state.get("Game","money","0").c_str(),live_state.get("Game","coupons","0").c_str());
        ImGui::BeginDisabled(battle);
        if(ImGui::Button("Set money and coupons to max"))send_request(live,"command=max_money\n",status);ImGui::SameLine();
        if(ImGui::Button("Open party heart gauges"))send_request(live,"command=purify_party\n",status);
        ImGui::EndDisabled();
        if(live_state.get("Game","walls_available","0")=="1") {
          bool walls=live_state.get("Game","walls","0")=="1";
          if(ImGui::Checkbox("Walk through walls",&walls))send_request(live,std::string("command=walls\nvalue=")+(walls?"1":"0")+"\n",status);
        }
        if(battle) {
          ImGui::SeparatorText("Battle");
          for(int i=0;i<8;i++){auto line=live_state.get("Battle","fighter"+std::to_string(i),"");if(line.empty())continue;auto f=fields(line);
            bool mine=f[0]=="player";int status_value=field_number(f,6);
            std::string shadow=field_number(f,5)==0?"":mine || status_value>=3?"  Shadow":status_value==2?"  SHADOW (lost before; snag it now)":"  SHADOW (not yet snagged)";
            ImGui::Text("%s: %s  Lv %d  HP %d/%d%s",mine?"You":"Opponent",f.size()>1?f[1].c_str():"?",field_number(f,2),field_number(f,3),field_number(f,4),shadow.c_str());}
          if(ImGui::BeginTable("moves",7,ImGuiTableFlags_RowBg|ImGuiTableFlags_SizingStretchProp)) {
            for(auto h:{"Move","Type","Category","Power","Accuracy","PP","Against opponent"})ImGui::TableSetupColumn(h);
            ImGui::TableHeadersRow();
            for(int i=0;i<4;i++){auto line=live_state.get("Battle","move"+std::to_string(i),"");if(line.empty())continue;auto f=fields(line);if(f.size()<8)continue;
              int power=field_number(f,2),accuracy=field_number(f,3);double effect=0;try{effect=std::stod(f[7]);}catch(...){}
              ImGui::TableNextRow();ImGui::TableNextColumn();ImGui::TextUnformatted(f[0].c_str());ImGui::TableNextColumn();ImGui::TextUnformatted(f[1].c_str());
              ImGui::TableNextColumn();ImGui::TextUnformatted(power<=0?"Status":field_number(f,4)==1?"Physical":"Special");
              ImGui::TableNextColumn();if(power>1)ImGui::Text("%d",power);else ImGui::TextUnformatted("—");
              ImGui::TableNextColumn();if(accuracy>0)ImGui::Text("%d",accuracy);else ImGui::TextUnformatted("—");
              ImGui::TableNextColumn();ImGui::Text("%d/%d",field_number(f,5),field_number(f,6));
              ImGui::TableNextColumn();ImGui::TextUnformatted(power<=0?"":effect==0?"No effect":effect>=4?"4x super effective":effect>=2?"Super effective":effect<=.25?"1/4 damage":effect<1?"Not very effective":"Normal");}
            ImGui::EndTable();
          }
          hint("Type effectiveness uses the opponent's current types. Abilities, weather, and held items can still change the result.");
        }
        ImGui::SeparatorText("Shadow Pokémon");
        int counts[5]{};std::vector<std::string> lost,waiting;
        for(int i=1;i<128;i++){auto line=live_state.get("Shadows","shadow"+std::to_string(i),"");if(line.empty())continue;auto f=fields(line);
          int value=std::clamp(field_number(f,1),0,4);counts[value]++;if(value==2)lost.push_back(f[0]);if(value==3)waiting.push_back(f[0]+" ("+std::to_string(std::max(0,field_number(f,2)))+"/"+std::to_string(field_number(f,3))+")");}
        ImGui::Text("Snagged %d  /  Purified %d  /  Lost to Miror B. %d  /  Seen %d  /  Not met %d",counts[3]+counts[4],counts[4],counts[2],counts[1],counts[0]);
        if(!lost.empty()&&ImGui::TreeNode("Lost Shadow Pokémon (Miror B. may have them)")){for(auto& n:lost)ImGui::BulletText("%s",n.c_str());ImGui::TreePop();}
        if(!waiting.empty()&&ImGui::TreeNode("Snagged, awaiting purification (heart gauge)")){for(auto& n:waiting)ImGui::BulletText("%s",n.c_str());ImGui::TreePop();}
        ImGui::SeparatorText("Party");
        static const char* natures[]={"Hardy","Lonely","Brave","Adamant","Naughty","Bold","Docile","Relaxed","Impish","Lax","Timid","Hasty","Serious","Jolly","Naive","Modest","Mild","Quiet","Bashful","Rash","Calm","Gentle","Sassy","Careful","Quirky"};
        static const char* stats[]={"HP","Attack","Defense","Sp. Atk","Sp. Def","Speed"};
        for(int i=0;i<6;i++){auto line=live_state.get("Party","party"+std::to_string(i),"");if(line.empty())continue;auto f=fields(line);if(f.size()<25)continue;
          ImGui::PushID(i);
          std::string label=(f[1].empty() || f[1]==f[0]?f[0]:f[1]+" ("+f[0]+")")+"  Lv "+f[2]+"  HP "+f[3]+"/"+f[4]+"  "+natures[std::clamp(field_number(f,5),0,24)]+(field_number(f,6)?"  Shiny":"");
          if(field_number(f,8)>=0)label+="  Heart gauge "+f[8];
          ImGui::TextUnformatted(label.c_str());ImGui::SameLine();
          ImGui::BeginDisabled(battle);
          if(ImGui::SmallButton(edit.slot==i?"Close editor":"Edit")){
            if(edit.slot==i)edit.slot=-1;else{edit.slot=i;edit.nature=field_number(f,5);edit.shiny=field_number(f,6);edit.ability=field_number(f,7);
              for(int s=0;s<6;s++){edit.ivs[s]=field_number(f,9+s);edit.evs[s]=field_number(f,15+s);}
              for(int s=0;s<4;s++)try{edit.moves[s]=std::stoi(f[21+s]);}catch(...){edit.moves[s]=0;}}
          }
          ImGui::EndDisabled();
          if(edit.slot==i && !battle) {
            ImGui::Indent();
            field("Nature");ImGui::Combo("##nature",&edit.nature,natures,25);
            ImGui::Checkbox("Shiny",&edit.shiny);ImGui::SameLine();ImGui::Checkbox("Second ability",&edit.ability);
            int total=0;for(int s=0;s<6;s++)total+=edit.evs[s];
            ImGui::TextUnformatted("IVs (0-31)");
            for(int s=0;s<6;s++){ImGui::PushID(s);ImGui::SetNextItemWidth(-1);ImGui::SliderInt("##iv",&edit.ivs[s],0,31,(std::string(stats[s])+" %d").c_str());ImGui::PopID();}
            ImGui::Text("EVs (0-255 each, %d/510 total)",total);
            for(int s=0;s<6;s++){ImGui::PushID(10+s);ImGui::SetNextItemWidth(-1);ImGui::SliderInt("##ev",&edit.evs[s],0,255,(std::string(stats[s])+" %d").c_str());ImGui::PopID();}
            ImGui::TextUnformatted("Moves");
            for(int s=0;s<4;s++){ImGui::PushID(20+s);std::string current="(none)";
              for(auto& [id,name]:move_names)if(id==edit.moves[s])current=name;
              if(edit.moves[s] && current=="(none)")current="Move "+std::to_string(edit.moves[s]);
              ImGui::SetNextItemWidth(-1);
              if(ImGui::BeginCombo("##move",current.c_str(),ImGuiComboFlags_HeightLarge)){
                if(ImGui::Selectable("(none)",edit.moves[s]==0))edit.moves[s]=0;
                for(auto& [id,name]:move_names)if(ImGui::Selectable((name+"##"+std::to_string(id)).c_str(),edit.moves[s]==id))edit.moves[s]=id;
                ImGui::EndCombo();}
              ImGui::PopID();}
            ImGui::BeginDisabled(total>510);
            if(ImGui::Button("Apply to this Pokémon")) {
              std::string body="command=edit\nslot="+std::to_string(i)+"\nnature="+std::to_string(edit.nature)+"\nshiny="+(edit.shiny?"1":"0")+"\nability="+(edit.ability?"1":"0")+"\nivs=";
              for(int s=0;s<6;s++)body+=std::to_string(edit.ivs[s])+(s<5?",":"\nevs=");
              for(int s=0;s<6;s++)body+=std::to_string(edit.evs[s])+(s<5?",":"\nmoves=");
              for(int s=0;s<4;s++)body+=std::to_string(edit.moves[s])+(s<3?",":"\n");
              send_request(live,body,status);
            }
            ImGui::EndDisabled();
            hint("Changing nature or shininess picks a new personality value with the same gender. Stats are recalculated. Unpurified Shadow Pokémon cannot be edited. Save in game to keep changes.");
            ImGui::Unindent();
          }
          ImGui::PopID();
        }
      }
    }
    if(page==10 && managed) {
      heading("Game files","Your disc, and the native code built from it on this computer.");
      ImGui::TextUnformatted("Pokémon XD: Gale of Darkness (USA)");
      hint(("Prepared in "+layout.root().string()).c_str());
      ImGui::Spacing();
      if(ImGui::Button("Rebuild native code")){ready=false;job.start(layout,{});}
      hint("Translates and builds the game module again from your extracted disc. Saves and settings are unchanged.");
      if(ImGui::Button("Use a different disc image..."))choose_disc();
      hint("The current game files are replaced only after the new disc is verified.");
      if(ImGui::Button("Open game folder"))open_folder(layout.root());
    }
    ImGui::EndChild();ImGui::EndDisabled();ImGui::Spacing();
    ImGui::BeginDisabled(child!=0);
    auto save=[&] {settings.save(p.user);dirty=false;status="Settings saved.";};
    ImGui::PushStyleColor(ImGuiCol_Button,ImVec4(.20f,.27f,.53f,1));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered,ImVec4(.28f,.36f,.66f,1));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive,ImVec4(.15f,.20f,.43f,1));
    ImGui::PushStyleColor(ImGuiCol_Text,ImVec4(1,1,1,1));
    if(ImGui::Button(child?"Game running":"Save & play",ImVec2(166*dpi,42*dpi)))try{save();launch();status="Game running. Close its window to change settings.";}catch(const std::exception& e){status=e.what();}
    ImGui::PopStyleColor(4);ImGui::SameLine();
    if(ImGui::Button("Save settings",ImVec2(145*dpi,42*dpi)))try{save();}catch(const std::exception& e){status=e.what();}
    auto save_min=ImGui::GetItemRectMin(),save_max=ImGui::GetItemRectMax();
    pointer_save={(save_min.x+save_max.x)/2,(save_min.y+save_max.y)/2};
    ImGui::SameLine();if(ImGui::Button("Revert",ImVec2(85*dpi,42*dpi)))try{settings=xd::Settings::load(p.user);dirty=false;status="Reloaded saved settings.";}catch(const std::exception& e){status=e.what();}
    ImGui::EndDisabled();
    if(child){ImGui::SameLine();if(ImGui::Button("Recovery snapshot",ImVec2(185*dpi,42*dpi)))try{
      auto path=p.user/"Recovery"/("slot-"+std::to_string(active_slot+1)+".sav");fs::create_directories(path.parent_path());
      xd::queue_command(p.control,"command=save_state\npath="+fs::absolute(path).string()+"\n");
      status="Recovery snapshot requested. Keep using ordinary in-game saves as well.";
    }catch(const std::exception& e){status=e.what();}}
    ImGui::SameLine();ImGui::SetCursorPosX(ImGui::GetWindowWidth()-114*dpi);
    if(ImGui::Button("Logs",ImVec2(90*dpi,42*dpi)))open_folder(p.user/"Logs");
    ImGui::Spacing();hint((std::string(dirty?"Unsaved changes. ":"")+status).c_str());
    }
    ImGui::End();ImGui::Render();
    if(capture)SDL_SetRenderTarget(renderer,capture);
    // Geometry and clip rectangles must share the logical-to-pixel transform.
    // The SDL renderer backend detects this scale and avoids scaling clips twice.
    SDL_SetRenderScale(renderer,io.DisplayFramebufferScale.x,io.DisplayFramebufferScale.y);
    SDL_SetRenderDrawColor(renderer,14,18,28,255);SDL_RenderClear(renderer);
    ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(),renderer);
    if(!p.screenshot.empty() && frames==(p.pointer_test?10:5)) {
      auto* pixels=SDL_RenderReadPixels(renderer,nullptr);
      if(!pixels || !SDL_SaveBMP(pixels,p.screenshot.c_str()))throw std::runtime_error(SDL_GetError());
      SDL_DestroySurface(pixels);quit=true;
    }
    if(capture)SDL_SetRenderTarget(renderer,nullptr);
    SDL_RenderPresent(renderer);++frames;SDL_Delay(10);
  }
  if(p.pointer_test && (!settings.fullscreen || dirty || !xd::Settings::load(p.user).fullscreen))
    throw std::runtime_error("Pointer test failed: fullscreen toggle and Save settings did not register.");
  ImGui_ImplSDLRenderer3_Shutdown();ImGui_ImplSDL3_Shutdown();ImGui::DestroyContext();SDL_DestroyTexture(capture);SDL_DestroyRenderer(renderer);SDL_DestroyWindow(window);for(auto* pad:opened_gamepads)SDL_CloseGamepad(pad);SDL_Quit();return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
