#include "RotationDeliveryDoubles.h"
int main(){
    Block itemBlock{99,false};LocalPlayer player;RotationAuthInputHook hook;auto& state=PlacementState::getInstance();
    auto reset=[&]{uninstallRotationDeliveryHook();state.resetWorldSession();state.setManualPlacementAllowedItems({});state.setEnabled(true);player=LocalPlayer{};player.inventory.items[0]={1,64,101,&itemBlock};player.region.cells[{-1,0,0}]={12,false};client={&player,&hook,true};clockMs=1000;gui=false;throwForward=false;forwarded.clear();lholo::place::projection::ghost={20,false};lholo::place::projection::missing=true;installRotationDeliveryHook();};
    auto queue=[&]{check(queueRotationPlacement(player,{},0,20,0,player.inventory.items[0],17,180,std::make_unique<ItemUseInventoryTransaction>()),"valid rotation is admitted");};
    reset();state.setManualMode(true);check(state.beginManualPress(1000,state.manualInputEpoch()),"Manual admission");queue();
    check(state.manualPlaceRequested()&&!state.recentPlacementActive(0,1000),"queue is not send/ack and retains Manual tap");
    PlayerAuthInputPacket input;auto flags=input.mInputData.get();hook.run(input);
    check(forwarded.size()==1&&forwarded[0].attached&&forwarded[0].rotation==Vec2{17,180},"one native input carries use plus interaction yaw");
    check(forwarded[0].main==Vec2{17,90}&&forwarded[0].head==91&&forwarded[0].camera==0&&forwarded[0].tick==1234,"main/head/camera/tick stay unchanged");
    check(forwarded[0].id==7&&forwarded[0].slots==33&&forwarded[0].net==101,"native ID/slots/transaction identity preserved");
    check(!input.mItemUseTransaction.get()&&input.mInteractRotation.get()==Vec2{17,23}&&input.mInputData.get()==flags,"packet fields restored after native forwarding");
    check(!state.manualPlaceRequested()&&state.recentPlacementActive(0,1499)&&!state.recentPlacementActive(0,1500),"Manual commit and 500ms lock start at forwarding only");
    hook.run(input);check(forwarded.size()==2&&!forwarded.back().attached,"queued use cannot replay on next native input");
    // Directional stair priming, off-axis input and interruption are covered
    // against the shared SDK boundary in BdsRotationDeliveryFixture.
    reset();queue();
    lholo::place::fast::protectedSlots=1;
    PlayerAuthInputPacket lockedInput;hook.run(lockedInput);
    check(!forwarded.back().attached,"locking a slot cancels queued placement");
    lholo::place::fast::protectedSlots=0;
    reset();
    check(!queueRotationPlacement(player,{},0,20,0,player.inventory.items[0],
        100.F,90.F,std::make_unique<ItemUseInventoryTransaction>()),"invalid pitch queue rejected");
    PlayerAuthInputPacket invalidPitch;hook.run(invalidPitch);
    check(!forwarded.back().attached,"out-of-range pitch cannot queue an interaction");
    reset();
    check(!queueRotationPlacement(player,{},0,20,0,player.inventory.items[0],
        std::numeric_limits<float>::quiet_NaN(),90.F,
        std::make_unique<ItemUseInventoryTransaction>()),"NaN queue rejected");
    PlayerAuthInputPacket nanPitch;hook.run(nanPitch);
    check(!forwarded.back().attached,"NaN pitch cannot queue an interaction");
    for(int reason=0;reason<11;++reason){reset();queue();
        switch(reason){case 0:clockMs=1500;break;case 1:state.setRangeEnabled(true);break;case 2:player.selected=1;break;case 3:player.inventory.items[0].mNetIdVariant.get()=202;break;case 4:player.inventory.items[0].mCount=63;break;case 5:player.region.cells[{}]={30,false};break;case 6:player.region.cells[{-1,0,0}]={13,false};break;case 7:lholo::place::projection::ghost.mNetworkId=21;break;case 8:gui=true;break;case 9:client.input=false;break;case 10:lholo::place::projection::missing=false;break;}
        PlayerAuthInputPacket packet;hook.run(packet);check(forwarded.size()==1&&!forwarded.back().attached&&!state.recentPlacementActive(0,clockMs),"stale/expired/changed material/support/session/input request rejects before attachment");
    }
    reset();queue();PlayerAuthInputPacket busy;busy.mInputData.get().insert(PlayerAuthInputPacketPayload::InputData::PerformItemInteraction);hook.run(busy);check(!forwarded.back().attached,"native interaction flags are not overwritten");
    clockMs=1050;PlayerAuthInputPacket fresh;hook.run(fresh);check(forwarded.back().attached,"busy packet defers to next fresh native input");
    reset();queue();PlayerAuthInputPacket interval;hook.run(interval);
    check(forwarded.size()==1&&forwarded.back().attached,
        "queued rotation attaches on first eligible native input without a send floor");
    hook.run(interval);check(forwarded.size()==2&&!forwarded.back().attached,
        "rotation request does not replay on another native input");
    reset();queue();state.suppressAutoPlacement(0,2000);hook.run(interval);check(!forwarded.back().attached,"queued automatic placement respects new break suppression");
    reset();state.setManualMode(true);check(state.beginManualPress(1000,state.manualInputEpoch()),"deferred Manual tap admitted");state.releaseManualPress();queue();state.setManualPlaceRequested(false);hook.run(interval);check(!forwarded.back().attached,"legacy fulfillment prevents deferred released tap from placing twice");
    reset();state.setManualMode(true);check(state.beginManualPress(1000,state.manualInputEpoch()),"deferred Manual hold admitted");queue();state.setManualPlaceRequested(false);state.setLastManualPlaceAt(1000);clockMs=1040;hook.run(interval);
    check(forwarded.back().attached,
        "held Manual use on a distinct cell has no artificial repeat interval");
    reset();state.setManualMode(true);check(state.beginManualPress(1000,state.manualInputEpoch()),"exempt-item change case admitted");queue();state.setManualPlacementAllowedItems({"minecraft:oak_trapdoor"});hook.run(interval);check(!forwarded.back().attached,"new Manual exempt item preserves vanilla ownership");
    reset();queue();PlayerAuthInputPacket stack;stack.mItemStackRequest=std::make_unique<int>(12);hook.run(stack);check(stack.mItemStackRequest.get()&&*stack.mItemStackRequest.get()==12&&!forwarded.back().attached,"native stack request preserved");
    reset();queue();PlayerAuthInputPacket stackFlag;stackFlag.mInputData.get().insert(PlayerAuthInputPacketPayload::InputData::PerformItemStackRequest);hook.run(stackFlag);check(!forwarded.back().attached,"native stack request flag alone retains native ownership");
    reset();queue();PlayerAuthInputPacket blockFlag;blockFlag.mInputData.get().insert(PlayerAuthInputPacketPayload::InputData::PerformBlockActions);hook.run(blockFlag);check(!forwarded.back().attached,"native block-action flag retains native ownership");
    reset();std::thread other([&]{queue();});other.join();PlayerAuthInputPacket packet;hook.run(packet);check(!forwarded.back().attached,"wrong thread cannot inspect native player or consume request");
    reset();queue();LoopbackPacketSender wrong;client.sender=&wrong;hook.run(packet);check(!forwarded.back().attached,"other sender cannot consume request");
    reset();queue();throwForward=true;hook.run(packet);check(!packet.mItemUseTransaction.get()&&packet.mInteractRotation.get()==Vec2{17,23},"ambiguous native forward fault restores packet fields");
    check(state.recentPlacementActive(0,1499),"ambiguous forwarding attempt also retains 500ms suppression");
    uninstallRotationDeliveryHook();
    std::printf("RotationDeliveryFixture: %d checks, %d failures; native serialization/server authority NOT_RUN\n",checks,failures);
    return failures?1:0;
}
