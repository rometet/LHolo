#include "api/HudControlApi.h"
#include "structure/StructureUiState.h"
#include "app/HookLifecycle.h"
#include "i18n/Translator.h"
#ifndef LHOLO_HUD_CONTROL_TEST
#include "plugin/LHolo.h"
#include "ll/api/mod/NativeMod.h"
#else
extern bool lholoHudControlTestEnabled();
#endif
#include <cstdio>
#include <array>
namespace {
using State=lholo::structure::detail::StructureUiState;
bool enabled(){
#ifdef LHOLO_HUD_CONTROL_TEST
    return lholoHudControlTestEnabled();
#else
    return lholo::LHolo::getInstance().getSelf().isEnabled();
#endif
}
uint32_t __cdecl count() {
    lholo::app::hook_lifecycle::DetourGuard admission;
    if(!admission)return 0;
    try{return enabled()?uint32_t(lholo::input::kHotkeyCount):0;}catch(...){return 0;}
}
uint32_t __cdecl readHotkey(uint32_t id,HudControlHotkeyV1* out) {
    lholo::app::hook_lifecycle::DetourGuard admission;
    if(!admission)return 0;
    try {
        if(!enabled()||!out||out->size!=sizeof(*out)||id>=lholo::input::kHotkeyCount)return 0;
        auto v=State::getInstance().hotkey(id);
        // Labels follow HotkeyId's persistent order. The array is sized from
        // the same constant, so adding a slot cannot silently shift an ABI
        // label; a missing entry is a compile error.
        static constexpr std::array<lholo::i18n::TextKey, lholo::input::kHotkeyCount> labels{
            lholo::i18n::TextKey::HotkeyOpenMenu,
            lholo::i18n::TextKey::HotkeyMoveLeft, lholo::i18n::TextKey::HotkeyMoveRight,
            lholo::i18n::TextKey::HotkeyMoveForward, lholo::i18n::TextKey::HotkeyMoveBackward,
            lholo::i18n::TextKey::HotkeyMoveUp, lholo::i18n::TextKey::HotkeyMoveDown,
            lholo::i18n::TextKey::HotkeyLayerIncrease, lholo::i18n::TextKey::HotkeyLayerDecrease,
            lholo::i18n::TextKey::HotkeyLoadProjection, lholo::i18n::TextKey::HotkeyCloseProjection,
            lholo::i18n::TextKey::HotkeyToggleManualPlace,
            lholo::i18n::TextKey::HotkeyOpenPlaced, lholo::i18n::TextKey::HotkeyOpenFiles,
            lholo::i18n::TextKey::HotkeyOpenVerification, lholo::i18n::TextKey::HotkeyOpenMaterials,
            lholo::i18n::TextKey::HotkeyToggleEasyPlace, lholo::i18n::TextKey::HotkeyToggleRangePlace,
            lholo::i18n::TextKey::HotkeyToggleEasyPlaceMulti,
        lholo::i18n::TextKey::HotkeyRadial
        };
        static_assert(labels.size()==lholo::input::kHotkeyCount,
            "every persistent hotkey slot needs an HUD-control label");
        HudControlHotkeyV1 next{};next.size=sizeof(next);next.id=id;next.key=v.key;
        next.modifiers=v.modifiers;
        // The menu key and the direct navigation routes also work while the
        // LHolo GUI is open. Ordinary movement/toggle slots are gameplay only.
        next.contexts=(id==0||lholo::input::isDirectMenuHotkey(id))?3u:1u;
        std::snprintf(next.label,sizeof(next.label),"%s",lholo::i18n::tr(labels[id]));
        *out=next;return 1;
    }catch(...){return 0;}
}
uint32_t __cdecl writeHotkey(uint32_t id,uint32_t key,uint32_t modifiers,uint32_t operation) {
    lholo::app::hook_lifecycle::DetourGuard admission;
    if(!admission)return 0;
    try {
        if(!enabled()||id>=lholo::input::kHotkeyCount||key>255||modifiers>7||operation>2||key==0x79||key==0x7A)return 0;
        auto& state=State::getInstance();state.stopHotkeyCapture();
        if(operation==0)state.setHotkey(id,key,modifiers);else if(operation==1)state.clearHotkey(id);else state.resetHotkey(id);
        state.resetHotkeyState();state.requestSettingsSave();return 1;
    }catch(...){return 0;}
}
uint32_t __cdecl readLayout(uint32_t id,HudControlLayoutV1* out){
    lholo::app::hook_lifecycle::DetourGuard admission;
    if(!admission)return 0;
    try{if(!enabled()||id>1||!out||out->size!=sizeof(*out))return 0;
        auto v=State::getInstance().hudLayout(id);*out={sizeof(*out),id,uint32_t(v.custom),uint32_t(v.anchor),v.x,v.y,v.scale};return 1;
    }catch(...){return 0;}
}
uint32_t __cdecl writeLayout(HudControlLayoutV1 const* value,uint32_t operation){
    lholo::app::hook_lifecycle::DetourGuard admission;
    if(!admission)return 0;
    try {if(!enabled()||!value||value->size!=sizeof(*value)||value->id>1||value->custom>1||operation>1)return 0;
        lholo::ui::HudLayout v{value->custom!=0,value->x,value->y,value->scale,int(value->anchor)};
        if(operation==1)v={};if(!lholo::ui::validHudLayout(v))return 0;
        auto& state=State::getInstance();state.setHudLayout(value->id,v);state.requestSettingsSave();return 1;
    }catch(...){return 0;}
}
}
extern "C" __declspec(dllexport) uint32_t __cdecl lholo_get_hud_control_api_v1(uint32_t version,HudControlApiV1* out) noexcept {
    lholo::app::hook_lifecycle::DetourGuard admission;
    if(!admission)return 0;
    try{if(!enabled()||version!=1||!out||out->size!=sizeof(*out))return 0;
        *out={sizeof(*out),1,count,readHotkey,writeHotkey,readLayout,writeLayout};return 1;
    }catch(...){return 0;}
}
