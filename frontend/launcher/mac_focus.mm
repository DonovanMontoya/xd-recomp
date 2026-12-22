// macOS gives another app the keyboard only when the active app hands it over, so
// a game started by the launcher can open behind it.
#import <AppKit/AppKit.h>

// Hands focus to the game once it has registered as an app. Returns true when
// there is nothing left to do: the game is active, or the player went elsewhere.
bool xd_mac_hand_focus(int pid) {
  NSRunningApplication* game=[NSRunningApplication runningApplicationWithProcessIdentifier:pid];
  if(!game || !game.finishedLaunching || game.activationPolicy!=NSApplicationActivationPolicyRegular)return false;
  if(game.active || !NSApp.active)return true;
  if(@available(macOS 14.0,*)) {
    [NSApp yieldActivationToApplication:game];
    [game activateFromApplication:NSRunningApplication.currentApplication options:NSApplicationActivateAllWindows];
  } else [game activateWithOptions:NSApplicationActivateAllWindows];
  return false;
}
