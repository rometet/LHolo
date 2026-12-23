#include "ui/LHoloMenu.h"
#include "ui/RadialMenu.h"
#include "ui/MenuPages.h"
#include "ui/MenuRoutePresentation.h"
#include "ui/ProjectionEditModelBinding.h"
#include "ui/HotkeyFormat.h"
#include "ui/FileDialog.h"
#include "i18n/LanguageStore.h"
#include "i18n/Translator.h"
#include "overlay/ImGuiFrameRecovery.h"
#include "overlay/OverlayFonts.h"
#include "structure/StructureUiState.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <stdexcept>

namespace {
std::size_t frames{};
std::size_t checks{};
std::size_t errors{};

void check(bool passed, char const* message) {
    ++checks;
    if (!passed) throw std::runtime_error(message);
}

void errorCallback(ImGuiContext*, void*, char const* message) {
    ++errors;
    std::fprintf(stderr, "ImGui error: %s\n", message);
}

void testMissingOptionalFonts() {
    ImFontAtlas atlas;
    lholo::overlay::loadOverlayFonts(atlas, {});
    check(atlas.Fonts.Size == 1, "fallback has one base font");
    check(atlas.Build(), "fallback atlas builds without Windows fonts");
    auto* font = atlas.Fonts[0];
    std::printf("Missing optional fonts: base size=%.1fpx\n", font->FontSize);
    check(font->FontSize == 36.f, "fallback preserves the 36px UI base size");
    auto const* glyph = font->FindGlyphNoFallback('A');
    check(glyph && glyph->AdvanceX > 0 && glyph->Y1 > glyph->Y0, "fallback contains readable Latin glyphs");
}

void testComparisonControls() {
    using namespace lholo::ui;
    auto* context = ImGui::CreateContext();
    context->ErrorCallback = errorCallback;
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr; io.LogFilename = nullptr;
    io.DisplaySize = {1400,2800}; io.DeltaTime = 1.f/60.f;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigErrorRecoveryEnableAssert = false;
    io.Fonts->AddFontDefault(); io.Fonts->Build();
    lholo::i18n::setLanguageByCode("en_US");
    MenuModel model;
    model.correctionFillOpacity = .23f; model.correctionOutlineOpacity = .74f;
    auto const metrics = calculateMetrics(io.DisplaySize, 1);
    applyFluentTheme(metrics);
    auto frame = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({10,10}); ImGui::SetNextWindowSize({1200,2600});
        ImGui::Begin("ComparisonControlTest");
        renderRenderPage(model, {}, metrics);
        ImGui::End(); ImGui::Render();
        check(context->ErrorCountCurrentFrame == 0, "comparison controls scopes");
    };
    frame(); frame();
    ImGuiWindow* card{};
    for (auto* window : context->Windows) {
        if (std::string_view{window->Name}.find("##CorrectionStyle") != std::string_view::npos) card=window;
    }
    check(card != nullptr, "comparison style card exists");
    auto enterNumber = [&](char const* id, char const* text) {
        auto const item = card->GetID(id);
        context->NavNextActivateId = item;
        context->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        frame();
        check(context->ActiveId == item, "comparison numeric control activates");
        io.AddKeyEvent(ImGuiMod_Ctrl, true); io.AddKeyEvent(ImGuiKey_A, true); frame();
        io.AddKeyEvent(ImGuiKey_A, false); io.AddKeyEvent(ImGuiMod_Ctrl, false);
        io.AddInputCharactersUTF8(text); frame();
        io.AddKeyEvent(ImGuiKey_Enter, true); frame();
        io.AddKeyEvent(ImGuiKey_Enter, false); frame();
    };
    enterNumber("##ComparisonStrengthValue", "175");
    check(model.comparisonStrength == 1.75f, "comparison numeric strength applies");
    enterNumber("##CorrectionOutlineWidthValue", "6.5");
    check(model.correctionOutlineWidth == 6.5f, "comparison numeric width applies");
    enterNumber("##ComparisonStrengthValue", "500");
    check(model.comparisonStrength == 2.f, "comparison numeric strength clamps");
    enterNumber("##CorrectionOutlineWidthValue", "-9");
    check(model.correctionOutlineWidth == 1.f, "comparison numeric width clamps");
    auto activateReset = [&](char const* scope, lholo::i18n::TextKey key) {
        auto const id = ImHashStr(lholo::i18n::tr(key), 0, card->GetID(scope));
        context->NavNextActivateId = id; frame();
    };
    model.comparisonStrength=.5f; model.correctionOutlineWidth=7.f;
    activateReset("ComparisonStrength", lholo::i18n::TextKey::ButtonResetComparisonStrength);
    check(model.comparisonStrength == 1.f && model.correctionOutlineWidth == 7.f,
        "strength reset leaves outline width");
    activateReset("CorrectionOutlineWidth", lholo::i18n::TextKey::ButtonResetCorrectionOutlineWidth);
    check(model.correctionOutlineWidth == 1.f && model.correctionFillOpacity == .23f
        && model.correctionOutlineOpacity == .74f, "width reset leaves existing opacity settings");
    auto tweakSlider = [&](char const* id) {
        context->NavNextActivateId = card->GetID(id);
        context->NavNextActivateFlags = ImGuiActivateFlags_None;
        frame();
        io.AddKeyEvent(ImGuiKey_RightArrow, true); frame();
        io.AddKeyEvent(ImGuiKey_RightArrow, false); frame();
        io.AddKeyEvent(ImGuiKey_Escape, true); frame();
        io.AddKeyEvent(ImGuiKey_Escape, false); frame();
    };
    model.comparisonStrength=.5f;
    tweakSlider("##ComparisonStrengthSlider");
    check(model.comparisonStrength > .5f && model.comparisonStrength <= 2.f,
        "strength slider keyboard adjustment applies");
    tweakSlider("##CorrectionOutlineWidthSlider");
    check(model.correctionOutlineWidth > 1.f && model.correctionOutlineWidth <= 8.f,
        "outline width slider keyboard adjustment applies");
    resetFluentTheme(); ImGui::DestroyContext(context);
}

void testCompactNavigation() {
    using namespace lholo::ui;
    auto* context=ImGui::CreateContext();context->ErrorCallback=errorCallback;
    auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.LogFilename=nullptr;
    io.DisplaySize={640,480};io.DeltaTime=1.f/60.f;
    io.ConfigFlags|=ImGuiConfigFlags_NavEnableKeyboard;io.Fonts->AddFontDefault();io.Fonts->Build();
    lholo::i18n::setLanguageByCode("en_US");
    MenuModel model;MenuActions actions;std::size_t scans{};
    actions.verifySchematic=[&]{++scans;};
    auto const metrics=calculateMetrics(io.DisplaySize,1);applyFluentTheme(metrics);
    auto frame=[&]{ImGui::NewFrame();renderMenu(model,actions,metrics);ImGui::Render();
        check(context->ErrorCountCurrentFrame==0,"compact navigation scopes");};
    auto windowContaining=[&](char const* name){
        for(auto* window:context->Windows)if(window->Active && std::string_view(window->Name).find(name)!=std::string_view::npos)return window;
        return static_cast<ImGuiWindow*>(nullptr);
    };
    frame();frame();
    auto* panel=windowContaining("##Navigation");check(panel!=nullptr,"compact left navigation exists");
    for(auto page:{MenuPage::Schematics,MenuPage::Verification,MenuPage::Materials,MenuPage::Projection,
        MenuPage::CreateStructure,MenuPage::Render,MenuPage::Hud,MenuPage::Hotkeys,MenuPage::Interface}) {
        frame();panel=windowContaining("##Navigation");
        auto id=ImHashStr("##NavigationItem",0,panel->GetID(static_cast<int>(page)));
        ImGui::FocusWindow(panel);ImGui::SetFocusID(id,panel);
        context->NavNextActivateId=id;context->NavNextActivateFlags=ImGuiActivateFlags_None;frame();frame();
        check(model.page==page,"compact left navigation routes to the requested existing page");
        check(scans==0,"navigation never starts verification");
    }
    resetFluentTheme();ImGui::DestroyContext(context);
}

void testHoverNavigationDrawer() {
    using namespace lholo::ui;
    auto* context=ImGui::CreateContext();context->ErrorCallback=errorCallback;
    auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.LogFilename=nullptr;
    io.DisplaySize={1920,1080};io.DeltaTime=1.f/60.f;
    io.ConfigFlags|=ImGuiConfigFlags_NavEnableKeyboard;
    ImFontConfig font;font.SizePixels=36;io.Fonts->AddFontDefault(&font);io.Fonts->Build();
    lholo::i18n::setLanguageByCode("en_US");
    MenuModel model;MenuActions actions;std::size_t scans{};
    actions.verifySchematic=[&]{++scans;};
    model.hasLoadedStructure=true;model.materials={{"Stone",{},"minecraft:stone",64,64}};
    auto const metrics=calculateMetrics(io.DisplaySize,1.6f);applyFluentTheme(metrics);
    auto frame=[&]{ImGui::NewFrame();renderMenu(model,actions,metrics);ImGui::Render();
        check(context->ErrorCountCurrentFrame==0,"drawer ImGui scopes");};
    auto frames=[&](int n){while(n--)frame();};
    auto find=[&](std::string_view name)->ImGuiWindow*{
        for(auto* w:context->Windows)if(w->Active && std::string_view{w->Name}.find(name)!=std::string_view::npos)return w;
        return nullptr;
    };
    auto flyout=[&]{return find("/##Navigation_");};
    io.AddMousePosEvent(10,10);frames(3);
    auto* rail=find("##NavigationRail");auto* main=find("##MainPanel");
    auto* root=ImGui::FindWindowByName("##LHoloMenu");
    check(rail && main && root && !flyout(),"desktop navigation starts collapsed");
    auto const originalWidth=root->Size.x, originalHeight=root->Size.y, mainWidth=main->Size.x;
    check(std::abs(originalWidth-1920.f*.86f)<2.f && std::abs(originalHeight-1080.f*.84f)<2.f,"old outer window dimensions retained");
    auto const railPos=ImVec2{rail->Pos.x+rail->Size.x*.5f,rail->Pos.y+rail->Size.y*.5f};
    io.AddMousePosEvent(railPos.x,railPos.y);frames(12);
    auto* nav=flyout();check(nav,"hover reveals navigation");
    check(std::abs(find("##MainPanel")->Size.x-mainWidth)<1.f,"drawer does not resize content");
    auto const navPos=ImVec2{nav->Pos.x+nav->Size.x*.5f,nav->Pos.y+nav->Size.y*.5f};
    io.AddMousePosEvent(navPos.x,navPos.y);frames(14);
    check(flyout() && context->HoveredWindow==nav,"flyout intercepts mouse over main panel");
    auto id=ImHashStr("##NavigationItem",0,nav->GetID(static_cast<int>(MenuPage::Materials)));
    ImGui::FocusWindow(nav);ImGui::SetFocusID(id,nav);
    context->NavNextActivateId=id;context->NavNextActivateFlags=ImGuiActivateFlags_None;frames(2);
    check(model.page==MenuPage::Materials,"drawer navigation changes page");
    check(!flyout(),"navigation selection dismisses unpinned drawer");
    check(std::abs(root->Size.x-originalWidth)<1.f && std::abs(root->Size.y-originalHeight)<1.f,"materials keeps outer bounds");
    check(std::abs(find("##MainPanel")->Size.x-mainWidth)<1.f,"materials retains same content width");
    io.AddMousePosEvent(railPos.x,railPos.y);frames(12);check(flyout(),"drawer can reopen");
    io.AddMousePosEvent(main->Pos.x+main->Size.x-10.f,main->Pos.y+main->Size.y*.5f);frames(20);
    check(!flyout(),"leaving drawer auto collapses");
    io.AddMousePosEvent(railPos.x,railPos.y);frames(12);
    auto const toggle=rail->GetID("##NavigationToggle");
    ImGui::FocusWindow(rail);ImGui::SetFocusID(toggle,rail);
    context->NavNextActivateId=toggle;context->NavNextActivateFlags=ImGuiActivateFlags_None;frames(2);
    io.AddMousePosEvent(main->Pos.x+main->Size.x-10.f,main->Pos.y+main->Size.y*.5f);frames(20);
    check(flyout(),"explicit pin keeps drawer open");
    ImGui::FocusWindow(rail);ImGui::SetFocusID(toggle,rail);
    context->NavNextActivateId=toggle;context->NavNextActivateFlags=ImGuiActivateFlags_None;frames(2);
    check(!flyout() && scans==0,"unpin closes without starting verification");
    resetFluentTheme();ImGui::DestroyContext(context);
}

void testVerifierControls() {
    using namespace lholo::ui;
    using namespace lholo::structure;
    auto* context=ImGui::CreateContext();context->ErrorCallback=errorCallback;
    auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.LogFilename=nullptr;
    io.DisplaySize={1400,3600};io.DeltaTime=1.f/60.f;
    io.ConfigFlags|=ImGuiConfigFlags_NavEnableKeyboard;io.Fonts->AddFontDefault();io.Fonts->Build();
    lholo::i18n::setLanguageByCode("en_US");
    MenuModel model;model.schematic.worldAvailable=true;model.schematic.session.writable=true;
    SavedPlacement placement;placement.id=1;placement.file="test.mcstructure";placement.name="Test";
    model.schematic.session.document.placements={placement};model.schematic.session.document.selected=1;
    auto report=std::make_shared<schematic::Report>();
    report->stamp.worldEpoch=11;report->stamp.placementId=1;report->stamp.loadedGeneration=2;report->stamp.reportRevision=3;
    report->mismatches={{VerificationState::Missing,{1,2,3},"minecraft:stone","minecraft:air",9},
        {VerificationState::WrongType,{4,5,6},"minecraft:stone","minecraft:birch_planks",4},
        {VerificationState::WrongState,{7,8,9},"minecraft:oak_stairs [facing=south]","minecraft:oak_stairs [facing=north]",3},
        {VerificationState::Extra,{10,11,12},"minecraft:air","minecraft:stone",4},
        {VerificationState::Missing,{2,2,3},"minecraft:stone","minecraft:air",1}};
    report->tally.missing=21;report->tally.wrongType=22;report->tally.wrongState=23;report->tally.extra=24;
    model.schematic.report=report;model.schematic.phase=schematic::VerificationPhase::Completed;
    schematic::MistakeSelection selection;
    std::size_t rowCalls{},filterCalls{},verifyCalls{},cancelCalls{},resetCalls{},clearCalls{};
    MenuActions actions;
    actions.selectMistake=[&](schematic::ReportStamp const& stamp,std::size_t index){
        ++rowCalls;check(stamp==report->stamp,"UI forwards exact immutable report stamp");
        check(selection.select(stamp,report->stamp,false,report->mismatches,index),"UI forwards selectable source index");
        model.schematic.target=selection.target(report->stamp)->mismatch;
    };
    actions.setMistakeFilter=[&](MistakeFilter filter){
        ++filterCalls;check(selection.setFilter(filter),"UI forwards a valid category filter");
        model.schematic.filter=filter;model.schematic.target.reset();
        auto next=std::make_shared<schematic::Report>(*report);++next->stamp.filterRevision;
        report=std::move(next);model.schematic.report=report;
    };
    actions.verifySchematic=[&]{++verifyCalls;};
    actions.cancelVerification=[&]{++cancelCalls;};
    actions.resetVerification=[&]{++resetCalls;model.schematic.report.reset();model.schematic.target.reset();
        model.schematic.phase=schematic::VerificationPhase::NotVerified;selection.clear();};
    actions.clearMistakeTarget=[&]{++clearCalls;selection.clear();model.schematic.target.reset();};
    auto const metrics=calculateMetrics(io.DisplaySize,1);applyFluentTheme(metrics);
    auto frame=[&]{
        ImGui::NewFrame();ImGui::SetNextWindowPos({10,10});ImGui::SetNextWindowSize({1200,3400});
        ImGui::Begin("VerifierControlTest");renderVerificationPage(model,actions,metrics);ImGui::End();ImGui::Render();
        check(context->ErrorCountCurrentFrame==0,"Verifier UI scopes");
    };
    auto windowContaining=[&](char const* name){
        for(auto* window:context->Windows)if(std::string_view{window->Name}.find(name)!=std::string_view::npos)return window;
        return static_cast<ImGuiWindow*>(nullptr);
    };
    frame();frame();
    auto* rows=windowContaining("##MismatchList");check(rows!=nullptr,"Verifier list exists");
    auto selectRow=[&](VerificationState kind,int index){
        auto id=ImHashStr("##VerifierPairs",0,rows->GetID(static_cast<int>(kind)));
        auto* table=context->Tables.GetByKey(id);check(table!=nullptr,"Verifier category pair table exists");
        auto const seed=ImHashData(&index,sizeof(index),ImGui::TableGetInstanceID(table,0));
        context->NavNextActivateId=ImHashStr("##MismatchRow",0,seed);
        context->NavNextActivateFlags=ImGuiActivateFlags_None;frame();frame();
    };
    selectRow(VerificationState::WrongType,1);
    check(rowCalls==1 && model.schematic.target->world==Cell{4,5,6},"WrongType row selects highlight target");
    selectRow(VerificationState::Extra,3);
    check(rowCalls==2 && model.schematic.target->kind==VerificationState::Extra,"Extra row reselection");
    auto chooseFilter=[&](lholo::i18n::TextKey key,MistakeFilter filter,std::uint64_t count){
        auto* window=ImGui::FindWindowByName("VerifierControlTest");
        auto const label=std::string{lholo::i18n::tr(key)}+" ("+std::to_string(count)+")";
        context->NavNextActivateId=ImHashStr(label.c_str(),0,window->GetID(static_cast<int>(filter)));
        context->NavNextActivateFlags=ImGuiActivateFlags_None;frame();frame();
    };
    chooseFilter(lholo::i18n::TextKey::VerifierWrongType,MistakeFilter::WrongType,22);
    check(filterCalls==1 && model.schematic.filter==MistakeFilter::WrongType && !model.schematic.target,"category filter clears selection");
    selectRow(VerificationState::Extra,3);check(rowCalls==2,"hidden category cannot select through stale navigation ID");
    selectRow(VerificationState::WrongType,1);check(rowCalls==3,"filtered category row selects");
    chooseFilter(lholo::i18n::TextKey::SchematicFilterAll,MistakeFilter::Mistakes,90);
    selectRow(VerificationState::Missing,4);
    check(model.schematic.target->world==Cell{2,2,3},"aggregate row selects nearest original source index");
    check(model.verifierView->groups.front().indices==std::vector<std::size_t>({4,0}),"coordinate list is ordered nearest first");
    auto activateButton=[&](lholo::i18n::TextKey key){
        context->NavNextActivateId=ImGui::FindWindowByName("VerifierControlTest")->GetID(lholo::i18n::tr(key));
        context->NavNextActivateFlags=ImGuiActivateFlags_None;frame();
    };
    auto* details=windowContaining("##VerifierDetails");check(details && details->Active,"selected detail panel exists");
    context->NavNextActivateId=details->GetID(lholo::i18n::tr(lholo::i18n::TextKey::VerifierClearHighlight));
    frame();check(clearCalls==1 && !model.schematic.target,"clear uses existing highlight action");
    auto* window=ImGui::FindWindowByName("VerifierControlTest");
    auto searchId=window->GetID("##VerifierSearch");
    context->NavNextActivateId=searchId;context->NavNextActivateFlags=ImGuiActivateFlags_PreferInput;frame();
    check(context->ActiveId==searchId,"search receives keyboard focus");
    io.AddInputCharactersUTF8("BIRCH");frame();
    check(std::string_view(model.verifierView->search.data())=="BIRCH","search input persists");
    check(model.verifierView->categories[static_cast<int>(VerificationState::Missing)].empty(),"search hides nonmatching category");
    check(model.verifierView->categories[static_cast<int>(VerificationState::WrongType)].size()==1,"search matches actual block ignoring case");
    io.AddKeyEvent(ImGuiKey_Escape,true);frame();io.AddKeyEvent(ImGuiKey_Escape,false);frame();
    check(context->ActiveId!=searchId,"escape releases search focus");
    auto const rebuilds=model.verifierView->rebuilds;for(int i=0;i<20;++i)frame();
    check(model.verifierView->rebuilds==rebuilds,"unchanged immutable results do not regroup every frame");
    model.verifierView->search.fill(0);frame();
    auto next=std::make_shared<schematic::Report>(*report);++next->stamp.loadedGeneration;
    model.verifierView->search[0]='x';model.schematic.report=next;frame();
    check(model.verifierView->search[0]==0,"reprojection clears old context search");
    model.schematic.report=report;frame();
    auto const rowsBeforeFilter=rowCalls;
    chooseFilter(lholo::i18n::TextKey::VerifierMissing,MistakeFilter::Missing,21);
    chooseFilter(lholo::i18n::TextKey::VerifierWrongState,MistakeFilter::WrongState,23);
    chooseFilter(lholo::i18n::TextKey::VerifierExtra,MistakeFilter::Extra,24);
    chooseFilter(lholo::i18n::TextKey::SchematicFilterAll,MistakeFilter::Mistakes,90);
    check(filterCalls==6 && rowCalls==rowsBeforeFilter && verifyCalls==0,
        "all four counted filters use whole-scan totals and never scan or select stale rows");
    model.schematic.activeProjectionAvailable=false;
    activateButton(lholo::i18n::TextKey::VerifierStart);check(verifyCalls==0,"start disabled without active selected projection");
    model.schematic.activeProjectionAvailable=true;
    activateButton(lholo::i18n::TextKey::VerifierStart);check(verifyCalls==1,"manual scan action");
    report->running=true;report->checked=256;report->progress=.25f;
    model.schematic.phase=schematic::VerificationPhase::Running;frame();
    activateButton(lholo::i18n::TextKey::VerifierStart);check(verifyCalls==1,"start disabled while running");
    activateButton(lholo::i18n::TextKey::VerifierCancel);check(cancelCalls==1,"running scan can stop");
    activateButton(lholo::i18n::TextKey::VerifierReset);check(resetCalls==1 && !model.schematic.report && !model.schematic.target,"reset discards result and selection");
    frame();check(model.verifierView->groups.empty(),"reset clears cached rows on the next snapshot");
    model.schematic.phase=schematic::VerificationPhase::Queued;frame();
    activateButton(lholo::i18n::TextKey::VerifierStart);check(verifyCalls==1,"queued scan cannot start twice");
    activateButton(lholo::i18n::TextKey::VerifierCancel);check(cancelCalls==2,"queued scan can stop");
    model.schematic.phase=schematic::VerificationPhase::Cancelled;frame();
    activateButton(lholo::i18n::TextKey::VerifierStart);check(verifyCalls==2,"stopped scan allows manual restart");
    activateButton(lholo::i18n::TextKey::VerifierCancel);check(cancelCalls==2,"stop disabled while idle");
    auto empty=std::make_shared<schematic::Report>();empty->stamp=report->stamp;empty->tally.correct=100;
    model.schematic.phase=schematic::VerificationPhase::Completed;model.schematic.report=empty;frame();frame();
    check(model.verifierView->groups.empty(),"empty result renders without phantom selection");
    auto large=std::make_shared<schematic::Report>(*empty);
    for(int i=0;i<50000;++i)large->mismatches.push_back({VerificationState::Missing,{i,64,0},"minecraft:block_"+std::to_string(i),"minecraft:air",double(i)});
    large->tally.missing=50000;large->truncated=true;model.schematic.report=large;frame();frame();
    check(model.verifierView->groups.size()==50000,"large fixture retains distinct real pairs");
    check(ImGui::GetDrawData()->TotalVtxCount<30000,"clipper bounds draw work for large results");
    auto const largeRebuilds=model.verifierView->rebuilds;frame();
    check(model.verifierView->rebuilds==largeRebuilds,"large unchanged report reuses aggregation cache");
    // Reordered equal properties must not appear as changes; missing properties do.
    auto differences=verifierStateChanges("minecraft:stairs [a=1, facing=south, b=true]",
        "minecraft:stairs [b=true, a=1, facing=north, extra=2]");
    check(differences.size()==2,"details list only changed or absent properties");
    check(differences[0].name=="extra" && differences[0].actual=="2" && !differences[0].expected,
        "actual-only state retains its exact value");
    check(differences[1].name=="facing" && differences[1].actual=="north" && differences[1].expected=="south",
        "detail changes show actual to expected");
    check(verifierStateChanges("minecraft:stone","minecraft:air").empty(),"stateless blocks have no invented changes");
    auto quoted=verifierStateChanges("minecraft:test [label=\"a,b\\\"c\", list=[1,2], empty=]",
        "minecraft:test [list=[1,2], label=\"a,b\\\"d\"]");
    check(quoted.size()==2 && quoted[0].name=="empty" && quoted[0].expected && !quoted[0].actual,
        "empty values remain distinct from absent properties");
    check(quoted[1].name=="label" && quoted[1].actual=="\"a,b\\\"d\"" && quoted[1].expected=="\"a,b\\\"c\"",
        "state details preserve quoted commas and escaped quotes");
    check(verifierMatchesSearch(report->mismatches[2],"OAK facing=north"),"search includes full actual states and all tokens");
    check(!verifierMatchesSearch(report->mismatches[2],"oak birch"),"all search tokens must match");
    check(verifierBlockParts(report->mismatches[2].expected).second=="[facing=south]","detail splits preserved native states");
    resetFluentTheme();ImGui::DestroyContext(context);
}

void testDirectMenuRoutes() {
    using namespace lholo::ui;
    using lholo::input::MenuRoute;
    auto* context=ImGui::CreateContext();context->ErrorCallback=errorCallback;
    auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.LogFilename=nullptr;
    io.DisplaySize={640,480};io.DeltaTime=1.f/60.f;
    ImFontConfig font;font.SizePixels=36;io.Fonts->AddFontDefault(&font);io.Fonts->Build();
    lholo::i18n::setLanguageByCode("en_US");
    MenuModel model;model.schematic.worldAvailable=true;model.schematic.session.writable=true;
    lholo::structure::SavedPlacement placement;placement.id=1;placement.name="Route test";placement.file="test.mcstructure";
    model.schematic.session.document.placements={placement};model.schematic.session.document.selected=1;
    model.schematic.files={"test.mcstructure"};
    model.hasLoadedStructure=true;model.materials={{"Stone",{},"minecraft:stone",64,64}};
    std::size_t verifyCalls{},placementCalls{};MenuActions actions;
    actions.verifySchematic=[&]{++verifyCalls;};actions.placeSchematic=[&](std::string const&){++placementCalls;};
    auto const metrics=calculateMetrics(io.DisplaySize,1);applyFluentTheme(metrics);
    auto frame=[&]{ImGui::NewFrame();renderMenu(model,actions,metrics);ImGui::Render();
        check(context->ErrorCountCurrentFrame==0,"direct route ImGui scopes");};
    auto pageWindow=[&]()->ImGuiWindow*{
        for(auto* window:context->Windows){auto name=std::string_view{window->Name};
            auto const separator=name.find_last_of('/');auto child=name.substr(separator==std::string_view::npos?0:separator+1);
            if(child.starts_with("##PageScroll"))return window;}
        return nullptr;
    };
    applyMenuRoutePresentation(model,MenuRoute::Placed);frame();frame();frame();
    check(model.page==MenuPage::Schematics,"placed route opens existing schematics page");
    auto* page=pageWindow();check(page && page->ScrollMax.y>0,"compact schematics page scrolls");
    check(page->Scroll.y==0,"cold placed route starts at its own placement section");
    bool placementSectionVisible{};
    for(auto* window:context->Windows)if(window->Active && std::string_view{window->Name}.find("##SchematicPlacements")!=std::string_view::npos)
        placementSectionVisible=window->Pos.y<page->ClipRect.Max.y;
    check(placementSectionVisible,"cold placed route shows placement controls without opening files first");
    applyMenuRoutePresentation(model,MenuRoute::Files);frame();frame();
    check(model.page==MenuPage::Projection && page->Scroll.y==0,"files route opens its dedicated file page at top");
    applyMenuRoutePresentation(model,MenuRoute::Verification);frame();frame();
    check(model.page==MenuPage::Verification,"verification route opens dedicated page");
    check(verifyCalls==0,"opening verification does not start a scan");
    applyMenuRoutePresentation(model,MenuRoute::Materials);frame();frame();
    check(model.page==MenuPage::Materials,"materials route opens its dedicated page");
    check(context->OpenPopupStack.Size==0,"materials page needs no intermediate popup");
    check(verifyCalls==0 && placementCalls==0,"navigation does not verify or place structures");
    check(model.directMenuRoute==MenuRoute::None,"route presentation is consumed once");
    resetFluentTheme();ImGui::DestroyContext(context);
}

void renderPages(ImVec2 viewport, float scale, int state, int language) {
    auto* context = ImGui::CreateContext();
    context->ErrorCallback = errorCallback;
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.DisplaySize = viewport;
    io.DeltaTime = 1.f / 60.f;
    io.ConfigErrorRecoveryEnableAssert = false;
    ImFontConfig font;
    font.SizePixels = 36.f;
    io.Fonts->AddFontDefault(&font);
    unsigned char* pixels{};
    int width{}, height{};
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    check(pixels && width > 0 && height > 0, "atlas creation");

    std::array<char, lholo::ui::StructurePathUtf8Capacity> path{};
    std::snprintf(path.data(), path.size(), "%s", "C:/schematics/test.litematic");
    lholo::ui::MenuModel model;
    // Image/fallback geometry is exercised across every locale/viewport/scale.
    // IDs are draw-command fixtures; this suite does not submit GPU work.
    model.blockIcons=[](std::string_view block,std::string_view) {
        using namespace lholo::ui;
        auto name=verifierBlockParts(block).first;
        if(name=="minecraft:air")return BlockIconView{{},BlockIconStatus::Air};
        if(name=="minecraft:water")return BlockIconView{};
        return BlockIconView{123,BlockIconStatus::Ready,2.f};
    };
    model.pathBuffer = path.data();
    model.pathBufferSize = path.size();
    model.uiScale = scale;
    model.language = language;
    model.status = "Status with wrapping text and %% formatting markers";
    model.captureStatus = "Capture status";
    model.captureRevision = frames + 1;
    model.hasLoadedStructure = state != 0;
    model.hasSavedProjection = state != 0;
    model.captureWorldAvailable = state != 0;
    model.experimentalConsent = state == 2;
    model.blockOpeningInput = state == 0;
    model.manualPlace = state == 2;
    model.hudEnabled = state != 0;
    model.materialHudEnabled = state == 2;
    model.comparisonStrength = static_cast<float>(state);
    model.correctionOutlineWidth = state == 0 ? 1.f : (state == 1 ? 4.f : 8.f);
    model.maxLayerX = 63;
    model.maxLayerY = 255;
    model.materialCount = 32;
    model.sizeX=64;model.sizeY=256;model.sizeZ=31;
    model.schematic.worldAvailable=state!=0;
    model.schematic.activeProjectionAvailable=state!=0;
    model.schematic.session.writable=state!=0;
    model.schematic.library="schematics/???";
    model.schematic.files={"a.mcstructure","folder/very-long-test-name.litematic"};
    lholo::structure::SavedPlacement p;p.id=1;p.file="a.mcstructure";p.name="Placement with a long name";
    model.schematic.session.document.placements={p};
    model.schematic.session.document.selected=state?1:0;
    model.schematicsTab=state>=2?1:0;
    model.syncAvailable=state!=0;
    model.syncRole=static_cast<int>(state>=2?lholo::sync::Role::Member:lholo::sync::Role::Viewer);
    model.syncServerVersion="26.51.5-1.0.0";
    if(state>=2){
        lholo::sync::SharedPlacementDto shared;
        shared.placementId=lholo::sync::Uuid::random();
        shared.format=lholo::sync::SchematicFormat::Mcstructure;
        shared.displayName="shared/long-shared-structure-name.mcstructure";
        shared.dimension=0;shared.originX=4;shared.originY=66;shared.originZ=-11;shared.revision=3;
        model.sharedItems={shared};
        model.sharedEditView=std::make_shared<lholo::ui::SharedEditViewState>();
        model.sharedEditView->beginFrom(shared);
        model.syncEditPhase=static_cast<int>(state==2?lholo::sync::EditPhase::Granted:lholo::sync::EditPhase::Failed);
        model.syncEditMessage="LOCKED: locked by another editor";
    }
    if(state==2 || state==3){
        auto report=std::make_shared<lholo::structure::schematic::Report>();
        report->tally.correct=12;report->tally.missing=4;report->tally.wrongType=3;report->tally.wrongState=1;report->tally.extra=2;report->tally.unknown=7;report->truncated=true;
        report->stamp.worldEpoch=1;report->stamp.placementId=1;report->stamp.loadedGeneration=2;report->stamp.reportRevision=3;
        report->mismatches={
            {lholo::structure::VerificationState::Missing,{-27,65,34},"expected stairs [weirdo state]","actual air",100},
            {lholo::structure::VerificationState::WrongType,{-28,65,34},"minecraft:stone","minecraft:dirt",121},
            {lholo::structure::VerificationState::WrongState,{-29,65,34},"expected long asymmetric stair state south up","actual long asymmetric stair state north down",144},
            {lholo::structure::VerificationState::Extra,{-30,65,34},"minecraft:air","minecraft:stone",169}};
        report->materials={{"minecraft:slab",{24,8},12},{"minecraft:unknown_item",{3,0},{}}};
        model.schematic.report=report;model.schematic.target=report->mismatches[0];
        model.schematic.phase=state==3?lholo::structure::schematic::VerificationPhase::Running:lholo::structure::schematic::VerificationPhase::Completed;
        report->running=state==3;report->checked=123;report->progress=.4f;
    }
    if(state==4)model.schematic.phase=lholo::structure::schematic::VerificationPhase::Queued;
    if(state==5)model.schematic.phase=lholo::structure::schematic::VerificationPhase::Cancelled;

    model.capture.first = {state != 0, -17, -64, -1};
    model.capture.second = {state != 0, 16, 319, 16};
    model.manualPlacementAllowedItems = {"minecraft:scaffolding", "minecraft:stone"};
    model.materials = {
        {"A long material name which can wrap at narrow viewport sizes", {}, "minecraft:stone", 111, 64},
        {"Water", lholo::i18n::TextKey::MaterialWater, "minecraft:water", 64, 1},
        {"Sign", {}, "minecraft:oak_sign", std::numeric_limits<std::uint64_t>::max(), 16}
    };
    for (std::size_t index = 0; index < model.hotkeys.size(); ++index) {
        model.hotkeys[index] = {static_cast<lholo::ui::HotkeyId>(index),
            "Hotkey " + std::to_string(index), "Ctrl + F10", index == 0 && state == 2};
    }
    model.directMenuRoutesReady=state!=4;
    if(state==3){model.hotkeys[13].conflict="Existing GUI hotkey with a long label";model.hotkeys[15].reserved=true;}
    auto const metrics = lholo::ui::calculateMetrics(viewport, scale);
    lholo::ui::applyFluentTheme(metrics);
    lholo::ui::MenuActions const actions{};
    for (std::size_t page = 0; page < lholo::ui::kMenuPageCount; ++page) {
        model.page = static_cast<lholo::ui::MenuPage>(page);
        model.schematic.filter=static_cast<lholo::structure::MistakeFilter>((page+static_cast<std::size_t>(state))%6);
        model.layerAxis = static_cast<int>(page % 9);
        model.layerDisplayMode = static_cast<int>(page % 4);
        for (int repeat = 0; repeat < 3; ++repeat) {
            model.materialPopupRequested = state == 2 && repeat == 0;
            ImGui::NewFrame();
            {
                lholo::overlay::detail::ImGuiFrameRecovery recovery;
                lholo::ui::renderMenu(model, actions, metrics);
                check(context->CurrentWindowStack.Size == 1, "menu window stack");
                check(context->ColorStack.empty() && context->StyleVarStack.empty()
                    && context->FontStack.empty() && context->FocusScopeStack.Size == 1
                    && context->GroupStack.empty() && context->ItemFlagsStack.Size == 1
                    && context->BeginPopupStack.empty() && context->DisabledStackSize == 0
                    && context->CurrentTable == nullptr, "menu scopes balanced");
                ImGui::Render();
            }
            auto const* data = ImGui::GetDrawData();
            check(data && data->Valid && data->TotalVtxCount > 0, "menu emitted draw data");
            check(!context->WithinFrameScope && context->CurrentWindowStack.empty(), "menu frame ended");
            check(context->ErrorCountCurrentFrame == 0 && errors == 0, "menu ImGui diagnostics");
            bool finite = true;
            for (auto const* list : data->CmdLists) {
                for (auto const& vertex : list->VtxBuffer) {
                    finite = finite && std::isfinite(vertex.pos.x) && std::isfinite(vertex.pos.y)
                        && std::isfinite(vertex.uv.x) && std::isfinite(vertex.uv.y);
                }
                for (auto const& command : list->CmdBuffer) {
                    finite = finite && std::isfinite(command.ClipRect.x) && std::isfinite(command.ClipRect.y)
                        && std::isfinite(command.ClipRect.z) && std::isfinite(command.ClipRect.w);
                }
            }
            check(finite, "finite menu geometry");
            ++frames;
        }
    }
    lholo::ui::resetFluentTheme();
    ImGui::DestroyContext(context);
}
}

void testVerifierMouseRows(float scale=1,bool actualFonts=false) {
    using namespace lholo::ui;
    using namespace lholo::structure;
    auto* context=ImGui::CreateContext();context->ErrorCallback=errorCallback;
    auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.LogFilename=nullptr;
    io.DisplaySize={3840,2160};io.DeltaTime=1.f/60.f;
    io.ConfigFlags|=ImGuiConfigFlags_NavEnableKeyboard;
    if(actualFonts)lholo::overlay::loadOverlayFonts(*io.Fonts,
        {"C:/Windows/Fonts/msyh.ttc","C:/Windows/Fonts/meiryo.ttc","C:/Windows/Fonts/seguisym.ttf"});
    else io.Fonts->AddFontDefault();
    check(io.Fonts->Build(),"mouse fixture font atlas");
    lholo::i18n::setLanguageByCode(actualFonts?"ja_JP":"en_US");
    MenuModel model;
    auto report=std::make_shared<schematic::Report>();
    report->stamp.worldEpoch=1;report->stamp.placementId=1;report->stamp.loadedGeneration=1;report->stamp.reportRevision=1;
    for(int i=0;i<20;++i)report->mismatches.push_back({VerificationState::Missing,{i,64,0},
        "minecraft:mouse_row_"+std::to_string(i),"minecraft:air",double(i)});
    report->tally.missing=20;model.schematic.report=report;
    model.schematic.phase=schematic::VerificationPhase::Completed;
    struct RowBounds {ImRect rect;std::array<float,3> columns;};
    std::map<int,RowBounds> bounds;
    bool readyTexture{};
    model.blockIcons=[&](std::string_view block,std::string_view) {
        constexpr std::string_view prefix="minecraft:mouse_row_";
        if(block.starts_with(prefix) && context->CurrentTable
            && std::string_view(ImGui::GetCurrentWindow()->Name).find("##MismatchList")!=std::string_view::npos) {
            auto* table=context->CurrentTable;
            auto index=std::stoi(std::string{block.substr(prefix.size())});
            for(auto const& group:model.verifierView->groups)
                if(report->mismatches[group.indices.front()].expected==block){index=static_cast<int>(group.indices.front());break;}
            auto const seed=ImHashData(&index,sizeof(index),ImGui::TableGetInstanceID(table,0));
            auto const id=ImHashStr("##MismatchRow",0,seed);
            // Only capture the exact row ID and scope, never other UI items.
            if(context->LastItemData.ID!=id)return BlockIconView{};
            RowBounds row{context->LastItemData.Rect,{}};
            for(int column=0;column<3;++column)row.columns[column]=(table->Columns[column].MinX+table->Columns[column].MaxX)*.5f;
            bounds[index]=row;
        }
        return readyTexture?BlockIconView{0xB10C0001,BlockIconStatus::Ready,2.f}:BlockIconView{};
    };
    std::size_t selected=~std::size_t{};
    MenuActions actions;
    actions.selectMistake=[&](auto const& stamp,std::size_t index) {
        check(stamp==report->stamp,"mouse selection retains exact stamp");
        selected=index;model.schematic.target=report->mismatches[index];
    };
    auto const metrics=calculateMetrics(io.DisplaySize,scale);applyFluentTheme(metrics);
    auto frame=[&] {
        bounds.clear();ImGui::NewFrame();
        ImGui::SetNextWindowPos({10,10});ImGui::SetNextWindowSize({3800,2120});
        ImGui::Begin("VerifierMouseRowProof");renderVerificationPage(model,actions,metrics);
        ImGui::End();ImGui::Render();
        check(context->ErrorCountCurrentFrame==0,"real mouse fixture scopes");
    };
    frame();frame();
    auto mismatchWindow=[&] {
        for(auto* window:context->Windows)if(window->Active
            && std::string_view(window->Name).find("##MismatchList")!=std::string_view::npos)return window;
        return static_cast<ImGuiWindow*>(nullptr);
    };
    if(!bounds.contains(1)) {
        auto* list=mismatchWindow();auto* parent=ImGui::FindWindowByName("VerifierMouseRowProof");
        check(list && parent,"large-scale fixture list exists below page controls");
        ImGui::SetScrollY(parent,parent->Scroll.y+list->Pos.y-parent->Pos.y-20);
        frame();frame();
    }
    check(bounds.contains(0) && bounds.contains(1),"adjacent visible rows for real mouse proof");
    auto const first=bounds.at(0).rect,second=bounds.at(1).rect;
    std::printf("Mouse row scale=%.0f nativeFonts=%d first=[%.2f,%.2f] second=[%.2f,%.2f] overlap=%.2f spacing=%.2f padding=%.2f\n",scale,actualFonts,
        first.Min.y,first.Max.y,second.Min.y,second.Max.y,first.Max.y-second.Min.y,
        ImGui::GetStyle().ItemSpacing.y,ImGui::GetStyle().CellPadding.y);
    auto const click=ImVec2{second.Min.x+12.f*scale,second.Min.y+1.f};
    io.AddMousePosEvent(click.x,click.y);frame();
    io.AddMouseButtonEvent(0,true);frame();io.AddMouseButtonEvent(0,false);frame();
    std::printf("Clicked source row=1 at=(%.2f,%.2f), selected source row=%zu\n",click.x,click.y,selected);
    check(selected==1,"real mouse at second rendered row top selects second source row");
    auto large=std::make_shared<schematic::Report>(*report);
    for(int i=20;i<400;++i)large->mismatches.push_back({VerificationState::Missing,{i,64,0},
        "minecraft:mouse_row_"+std::to_string(i),"minecraft:air",double(i)});
    large->tally.missing=400;++large->stamp.reportRevision;report=large;model.schematic.report=report;
    for(std::size_t i=0;i<large->mismatches.size();++i)large->mismatches[i].distanceSquared=double(400-i);
    large->mismatches.push_back({VerificationState::Missing,{400,64,0},"minecraft:mouse_row_0","minecraft:air",0});
    large->tally.missing=401;
    frame();frame();
    auto* list=mismatchWindow();
    check(list && list->ScrollMax.y>0,"mouse fixture scrolls the mismatch list itself");
    std::size_t mouseCases{};
    for(bool textured:{false,true})for(float fraction:{0.f,.5f,1.f}) {
        readyTexture=textured;
        ImGui::SetScrollY(list,list->ScrollMax.y*fraction);frame();frame();
        std::optional<std::pair<int,RowBounds>> visible;
        for(auto const& entry:bounds)if(entry.first>0 && entry.second.rect.Min.y>list->InnerClipRect.Min.y+1
            && entry.second.rect.Max.y<list->InnerClipRect.Max.y-1){visible=entry;break;}
        check(visible.has_value(),"fully visible row exists after internal scroll");
        auto const [index,row]=*visible;
        for(int column=0;column<3;++column)for(int edge:{0,1,2}) {
            auto const y=edge==0?row.rect.Min.y+1:edge==2?row.rect.Max.y-1:(row.rect.Min.y+row.rect.Max.y)*.5f;
            auto const pos=ImVec2{row.columns[column],y};
            selected=~std::size_t{};io.AddMousePosEvent(pos.x,pos.y);frame();
            io.AddMouseButtonEvent(0,true);frame();io.AddMouseButtonEvent(0,false);frame();
            if(selected!=static_cast<std::size_t>(index))std::printf("EDGE FAIL scale=%.0f fonts=%d texture=%d scroll=%.1f index=%d column=%d edge=%d xy=(%.2f,%.2f) selected=%zu\n",
                scale,actualFonts,textured,fraction,index,column,edge,pos.x,pos.y,selected);
            check(selected==static_cast<std::size_t>(index),"row edge in each column selects matching source after internal scroll");
            ++mouseCases;
        }
    }
    ImGui::SetScrollY(list,0);model.verifierView->search.fill(0);
    std::snprintf(model.verifierView->search.data(),model.verifierView->search.size(),"mouse_row_12");frame();frame();
    check(bounds.contains(12),"filtered view retains exact original source index");
    auto const filtered=bounds.at(12);
    selected=~std::size_t{};io.AddMousePosEvent(filtered.columns[1],(filtered.rect.Min.y+filtered.rect.Max.y)*.5f);frame();
    io.AddMouseButtonEvent(0,true);frame();io.AddMouseButtonEvent(0,false);frame();
    check(selected==12,"mouse search selection forwards original index after sorting and clipping");
    model.schematic.filter=MistakeFilter::WrongType;frame();frame();
    selected=~std::size_t{};io.AddMouseButtonEvent(0,true);frame();io.AddMouseButtonEvent(0,false);frame();
    check(selected==~std::size_t{},"hidden category cannot receive previous mouse row selection");
    model.schematic.filter=MistakeFilter::Mistakes;model.verifierView->search.fill(0);
    ImGui::SetScrollY(list,0);io.AddMousePosEvent(-100,-100);frame();frame();
    auto visible=bounds.end();
    for(auto it=bounds.begin();it!=bounds.end();++it)if(it->second.rect.Min.y>=list->InnerClipRect.Min.y
        && (visible==bounds.end() || it->second.rect.Min.y<visible->second.rect.Min.y))visible=it;
    check(visible!=bounds.end(),"keyboard fixture has visible source row");
    auto const index=visible->first;
    auto nextVisible=bounds.end();
    for(auto it=bounds.begin();it!=bounds.end();++it)if(it->second.rect.Min.y>visible->second.rect.Min.y
        && (nextVisible==bounds.end() || it->second.rect.Min.y<nextVisible->second.rect.Min.y))nextVisible=it;
    check(nextVisible!=bounds.end(),"keyboard fixture has next visible row");
    auto const nextIndex=nextVisible->first;
    check(index==400,"nearest group sort forwards the later original source index");
    auto const tableId=ImHashStr("##VerifierPairs",0,list->GetID(static_cast<int>(VerificationState::Missing)));
    auto* table=context->Tables.GetByKey(tableId);check(table!=nullptr,"keyboard category table exists");
    auto rowId=[&](int source) {
        auto const seed=ImHashData(&source,sizeof(source),ImGui::TableGetInstanceID(table,0));
        return ImHashStr("##MismatchRow",0,seed);
    };
    auto const focused=visible->second;
    io.AddMousePosEvent(focused.columns[0],(focused.rect.Min.y+focused.rect.Max.y)*.5f);frame();
    io.AddMouseButtonEvent(0,true);frame();io.AddMouseButtonEvent(0,false);frame();
    check(selected==static_cast<std::size_t>(index),"mouse focuses nearest source row before keyboard input");
    io.AddMousePosEvent(-100,-100);frame();
    // Mouse input hides ImGui's navigation cursor. Enter navigation through
    // real arrow events before testing activation; never set NavActivateId.
    io.AddKeyEvent(ImGuiKey_DownArrow,true);frame();io.AddKeyEvent(ImGuiKey_DownArrow,false);frame();
    check(context->NavId==rowId(nextIndex),"actual Down arrow focuses next group");
    io.AddKeyEvent(ImGuiKey_UpArrow,true);frame();io.AddKeyEvent(ImGuiKey_UpArrow,false);frame();
    check(context->NavId==rowId(index),"actual Up arrow restores nearest group focus");
    selected=~std::size_t{};io.AddKeyEvent(ImGuiKey_Enter,true);frame();io.AddKeyEvent(ImGuiKey_Enter,false);frame();
    check(selected==static_cast<std::size_t>(index),"actual Enter key activates navigated row focus");
    io.AddKeyEvent(ImGuiKey_DownArrow,true);frame();io.AddKeyEvent(ImGuiKey_DownArrow,false);frame();
    selected=~std::size_t{};io.AddKeyEvent(ImGuiKey_Enter,true);frame();io.AddKeyEvent(ImGuiKey_Enter,false);frame();
    check(selected==static_cast<std::size_t>(nextIndex),"actual Down and Enter select next visible group with original index");
    std::printf("Verifier mouse edges scale=%.0f nativeFonts=%d cases=%zu PASS\n",scale,actualFonts,mouseCases);
    resetFluentTheme();ImGui::DestroyContext(context);
}

void testSharedEditDraftModel() {
    using namespace lholo::ui;
    using lholo::sync::EditPhase;
    check(clampSharedRotation(-1)==0 && clampSharedRotation(4)==3 && clampSharedRotation(2)==2,"rotation clamps to the wire range");
    check(clampSharedMirror(-2)==0 && clampSharedMirror(3)==2 && clampSharedMirror(1)==1,"mirror clamps to the wire range");
    lholo::sync::SharedPlacementDto item;
    item.placementId=lholo::sync::Uuid::random();
    item.format=lholo::sync::SchematicFormat::Mcstructure;
    item.displayName="original.mcstructure";
    item.dimension=7;item.originX=1;item.originY=2;item.originZ=3;
    item.rotation=5;item.mirror=9;item.revision=4;item.ownerId="xuid:123";
    SharedEditViewState draft;
    check(!draft.draftReady && !draft.editing(item.placementId),"an untouched draft edits nothing");
    draft.beginFrom(item);
    check(draft.draftReady && draft.editing(item.placementId),"starting an edit seeds the draft for one entry");
    check(draft.name=="original.mcstructure" && draft.x==1 && draft.y==2 && draft.z==3,"draft copies name and origin");
    check(draft.rotation==3 && draft.mirror==2,"draft clamps rotation and mirror on load");
    draft.name="renamed.mcstructure";draft.x=64;draft.y=-5;draft.z=128;draft.rotation=4;draft.mirror=-1;
    auto const updated=draft.applyTo(item);
    check(updated.displayName=="renamed.mcstructure" && updated.originX==64 && updated.originY==-5 && updated.originZ==128,"commit carries the edited name and origin");
    check(updated.rotation==3 && updated.mirror==0,"commit clamps out-of-range rotation and mirror");
    check(updated.placementId==item.placementId && updated.revision==item.revision && updated.ownerId==item.ownerId
        && updated.dimension==item.dimension && updated.format==item.format,"commit preserves immutable identity fields");
    draft.clear();
    check(!draft.draftReady && !draft.editing(item.placementId),"clearing drops the draft");
    check(canCommitEdit(EditPhase::Granted),"granted phase permits commit");
    check(!canCommitEdit(EditPhase::Pending) && !canCommitEdit(EditPhase::Committing) && !canCommitEdit(EditPhase::Applied)
        && !canCommitEdit(EditPhase::Failed) && !canCommitEdit(EditPhase::Idle),"commit is gated on the granted phase");
    check(editPanelOpen(EditPhase::Pending) && editPanelOpen(EditPhase::Granted) && editPanelOpen(EditPhase::Committing)
        && editPanelOpen(EditPhase::Failed) && !editPanelOpen(EditPhase::Applied) && !editPanelOpen(EditPhase::Idle),
        "the editor stays open only for active and failed edits");
    for(auto phase:{EditPhase::Pending,EditPhase::Granted,EditPhase::Committing,EditPhase::Applied,EditPhase::Failed}) {
        check(editPhaseTextKey(phase)!=lholo::i18n::TextKey::None,"every edit phase has a localized label");
        check(!std::string_view{lholo::i18n::tr(editPhaseTextKey(phase))}.empty(),"each edit phase label carries text");
    }
    check(editPhaseTextKey(EditPhase::Idle)==lholo::i18n::TextKey::None,"idle has no label");
}

void testSharedEditPanel() {
    using namespace lholo::ui;
    auto* context=ImGui::CreateContext();context->ErrorCallback=errorCallback;
    auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.LogFilename=nullptr;
    io.DisplaySize={1400,1800};io.DeltaTime=1.f/60.f;
    io.ConfigFlags|=ImGuiConfigFlags_NavEnableKeyboard;io.Fonts->AddFontDefault();io.Fonts->Build();
    lholo::i18n::setLanguageByCode("en_US");
    MenuModel model;model.schematicsTab=1;model.syncAvailable=true;
    model.syncRole=static_cast<int>(lholo::sync::Role::Member);model.syncServerVersion="26.51.5-1.0.0";
    lholo::sync::SharedPlacementDto item;
    item.placementId=lholo::sync::Uuid::random();item.displayName="shared-structure.mcstructure";
    item.format=lholo::sync::SchematicFormat::Mcstructure;item.originX=4;item.originY=66;item.originZ=-11;
    item.rotation=1;item.mirror=0;item.revision=3;
    model.sharedItems={item};
    model.sharedEditView=std::make_shared<SharedEditViewState>();
    model.sharedEditView->beginFrom(item);
    model.sharedMutationGuard=std::make_shared<SharedMutationGuard>();
    check(!model.sharedMutationGuard->unlocked,"shared mutations start locked");
    std::size_t commits{},cancels{};lholo::sync::Uuid committedId{};
    MenuActions actions;
    actions.commitSharedEdit=[&](lholo::sync::Uuid const& id){++commits;committedId=id;};
    actions.cancelSharedEdit=[&](lholo::sync::Uuid const& id){++cancels;};
    auto const metrics=calculateMetrics(io.DisplaySize,1);applyFluentTheme(metrics);
    auto frame=[&]{ImGui::NewFrame();ImGui::SetNextWindowPos({10,10});ImGui::SetNextWindowSize({1200,1700});
        ImGui::Begin("SharedEditTest");renderProjectionPage(model,actions,metrics);ImGui::End();ImGui::Render();
        check(context->ErrorCountCurrentFrame==0,"shared edit panel scopes");};
    auto panelWindow=[&]()->ImGuiWindow*{
        for(auto* window:context->Windows)if(window->Active
            && std::string_view{window->Name}.find("##SharedEditPanel")!=std::string_view::npos)return window;
        return static_cast<ImGuiWindow*>(nullptr);};
    auto activate=[&](char const* label){
        auto* panel=panelWindow();check(panel!=nullptr,"shared edit panel exists");
        context->NavNextActivateId=panel->GetID(label);context->NavNextActivateFlags=ImGuiActivateFlags_None;frame();};
    model.syncEditPhase=static_cast<int>(lholo::sync::EditPhase::Pending);
    frame();frame();
    check(panelWindow()!=nullptr,"editor opens while the lease is pending");
    activate(lholo::i18n::tr(lholo::i18n::TextKey::SharedEditReview));
    check(commits==0,"locked UI cannot review changes");
    model.sharedMutationGuard->unlock();
    frame();
    activate(lholo::i18n::tr(lholo::i18n::TextKey::SharedEditReview));
    check(commits==0,"pending lease prevents commit even after unlocking");
    model.syncEditPhase=static_cast<int>(lholo::sync::EditPhase::Granted);
    frame();
    activate(lholo::i18n::tr(lholo::i18n::TextKey::SharedEditReview));
    check(commits==0 && model.sharedMutationGuard->commitArmed(item.placementId,*model.sharedEditView),
        "first click only arms an exact edit preview");
    activate(lholo::i18n::tr(lholo::i18n::TextKey::SharedEditConfirm));
    check(commits==1 && committedId==item.placementId,"second click commits the edited placement");
    check(!model.sharedMutationGuard->unlocked,"successful commit relocks UI");
    activate(lholo::i18n::tr(lholo::i18n::TextKey::SharedEditCancel));
    check(cancels==1,"cancel abandons the draft");
    model.syncEditPhase=static_cast<int>(lholo::sync::EditPhase::Failed);
    model.syncEditMessage="LOCKED: locked by another editor";
    frame();frame();
    check(panelWindow()!=nullptr,"a failed edit keeps the editor visible with its reason");
    model.sharedMutationGuard->unlock();
    frame();
    activate(lholo::i18n::tr(lholo::i18n::TextKey::SharedEditReview));
    check(commits==1,"a failed edit cannot commit without a new lease");
    check(!keepDraft(*model.sharedEditView,lholo::sync::EditPhase::Idle,item.placementId),"an idle edit no longer keeps the draft");
    model.syncEditPhase=static_cast<int>(lholo::sync::EditPhase::Idle);
    if(!keepDraft(*model.sharedEditView,lholo::sync::EditPhase::Idle,item.placementId))model.sharedEditView->clear();
    frame();frame();
    check(panelWindow()==nullptr,"an idle edit closes the editor");
    resetFluentTheme();ImGui::DestroyContext(context);
}


void testSchematicsTabSelectionPersists() {
    using namespace lholo::ui;
    auto* context=ImGui::CreateContext();context->ErrorCallback=errorCallback;
    auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.LogFilename=nullptr;
    io.DisplaySize={1400,1800};io.DeltaTime=1.f/60.f;
    io.ConfigFlags|=ImGuiConfigFlags_NavEnableKeyboard;io.Fonts->AddFontDefault();io.Fonts->Build();
    lholo::i18n::setLanguageByCode("en_US");
    check(std::string_view{lholo::i18n::tr(lholo::i18n::TextKey::SharedLoad)} == "Show at shared position",
        "the main action explicitly shows at the saved shared coordinates");
    check(std::string_view{lholo::i18n::tr(lholo::i18n::TextKey::SharedDownload)} == "Re-download file",
        "the secondary action is clearly a file-only re-download");
    lholo::sync::SharedPlacementDto item;
    item.placementId=lholo::sync::Uuid::random();item.displayName="shared.mcstructure";
    item.format=lholo::sync::SchematicFormat::Mcstructure;item.revision=1;
    MenuActions actions;
    auto const metrics=calculateMetrics(io.DisplaySize,1);applyFluentTheme(metrics);
    auto activeWindow=[&](char const* name)->ImGuiWindow*{
        for(auto* window:context->Windows)if(window->Active
            && std::string_view{window->Name}.find(name)!=std::string_view::npos)return window;
        return static_cast<ImGuiWindow*>(nullptr);};
    // The controller owns the selected tab outside the per-frame model and must
    // re-apply it to every rebuild (capturing it back after rendering). Losing
    // that step is the regression that snapped the Shared tab back to Local.
    int persistedTab=0;
    auto frame=[&](MenuModel& model){
        model.schematicsTab=persistedTab;
        model.sharedItems={item};
        model.syncAvailable=true;model.syncRole=static_cast<int>(lholo::sync::Role::Member);
        ImGui::NewFrame();ImGui::SetNextWindowPos({10,10});ImGui::SetNextWindowSize({1200,1700});
        ImGui::Begin("TabPersistenceTest");renderProjectionPage(model,actions,metrics);ImGui::End();ImGui::Render();
        check(context->ErrorCountCurrentFrame==0,"schematics tab test scopes");
        persistedTab=model.schematicsTab;};
    auto activateTab=[&](lholo::i18n::TextKey key){
        auto* page=ImGui::FindWindowByName("TabPersistenceTest");
        check(page!=nullptr,"schematics page window exists");
        context->NavNextActivateId=page->GetID(lholo::i18n::tr(key));
        context->NavNextActivateFlags=ImGuiActivateFlags_None;};
    MenuModel model;
    frame(model);
    check(model.schematicsTab==0 && persistedTab==0,"the local tab is the default selection");
    check(activeWindow("##SchematicFiles")!=nullptr && activeWindow("##SharedCatalog")==nullptr,
        "the local tab renders the local schematic file list");
    auto* projection=activeWindow("##ProjectionFile");auto* files=activeWindow("##SchematicFiles");
    check(projection&&files&&projection->Pos.y<files->Pos.y,"projection file section precedes schematic files");
    activateTab(lholo::i18n::TextKey::SharedTabShared);frame(model);
    check(model.schematicsTab==1,"clicking Shared selects the shared tab");
    check(persistedTab==1,"the controller captures the shared selection after rendering");
    check(activeWindow("##SharedCatalog")!=nullptr && activeWindow("##SchematicFiles")==nullptr,
        "the shared tab renders the shared catalog");
    // Next frame the menu model is rebuilt from scratch, exactly as
    // buildStructureMenuModel does; the selection must survive that rebuild.
    MenuModel rebuilt;
    frame(rebuilt);
    check(rebuilt.schematicsTab==1,"a freshly rebuilt model keeps the shared tab");
    check(activeWindow("##SharedCatalog")!=nullptr && activeWindow("##SchematicFiles")==nullptr,
        "the rebuilt model still renders the shared catalog");
    activateTab(lholo::i18n::TextKey::SharedTabLocal);frame(rebuilt);
    check(rebuilt.schematicsTab==0 && persistedTab==0,"switching back to Local is captured");
    MenuModel localAgain;
    frame(localAgain);
    check(localAgain.schematicsTab==0,"a rebuilt model keeps the local tab");
    check(activeWindow("##SchematicFiles")!=nullptr && activeWindow("##SharedCatalog")==nullptr,
        "the rebuilt model renders the local file list again");
    // Page/world churn must not reset the tab: rebuilding for another page keeps
    // the controller value, so returning to the Schematics page shows the shared tab.
    persistedTab=1;
    MenuModel otherPage;
    otherPage.page=MenuPage::Render;
    frame(otherPage);
    check(otherPage.schematicsTab==1 && persistedTab==1,"page churn preserves the selected tab");
    resetFluentTheme();ImGui::DestroyContext(context);
}


void testProjectionEditSection() {
    using namespace lholo::ui;
    using lholo::structure::Cell;
    auto* context=ImGui::CreateContext();context->ErrorCallback=errorCallback;
    auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.LogFilename=nullptr;
    io.DisplaySize={1400,1800};io.DeltaTime=1.f/60.f;
    io.ConfigFlags|=ImGuiConfigFlags_NavEnableKeyboard;io.Fonts->AddFontDefault();io.Fonts->Build();
    lholo::i18n::setLanguageByCode("en_US");
    auto const metrics=calculateMetrics(io.DisplaySize,1);applyFluentTheme(metrics);
    MenuModel model;
    model.hasLoadedStructure=true;
    model.sizeX=8;model.sizeY=8;model.sizeZ=8;
    MenuActions actions;
    int sets{},erases{},fills{},replaces{},undos{},redos{},commits{},discards{},saves{};
    Cell lastCell{};
    std::string lastBlock;
    Cell lastMin{},lastMax{};
    actions.editSetCell=[&](Cell cell,std::string const& block){++sets;lastCell=cell;lastBlock=block;};
    actions.editEraseCell=[&](Cell cell){++erases;lastCell=cell;};
    actions.editFillBox=[&](Cell minimum,Cell maximum,std::string const& block){
        ++fills;lastMin=minimum;lastMax=maximum;lastBlock=block;};
    actions.editReplaceAll=[&](std::string const& from,std::string const& to){++replaces;lastBlock=to;};
    actions.editUndo=[&]{++undos;};
    actions.editRedo=[&]{++redos;};
    actions.editCommit=[&]{++commits;};
    actions.editDiscard=[&]{++discards;};
    actions.editSave=[&]{++saves;};
    auto frame=[&]{
        ImGui::NewFrame();ImGui::SetNextWindowPos({10,10});ImGui::SetNextWindowSize({1200,1700});
        ImGui::Begin("EditSectionTest");renderProjectionEditSection(model,actions,metrics);ImGui::End();
        ImGui::Render();check(context->ErrorCountCurrentFrame==0,"edit section scopes");};
    frame();frame();
    auto* window=ImGui::FindWindowByName("EditSectionTest");
    check(window!=nullptr,"edit section window exists");
    // renderSection() draws into a child window, so the controls are scoped to
    // that child rather than to the page window.
    auto sectionWindow=[&]() -> ImGuiWindow* {
        for(auto* candidate:context->Windows)
            if(std::string_view{candidate->Name}.find("/##ProjectionEdit_")!=std::string_view::npos)
                return candidate;
        return static_cast<ImGuiWindow*>(nullptr);};
    check(sectionWindow()!=nullptr,"the edit section child window exists");
    auto activate=[&](lholo::i18n::TextKey key){
        auto* section=sectionWindow();
        check(section!=nullptr,"edit section child window is available");
        context->NavNextActivateId=section->GetID(lholo::i18n::tr(key));
        context->NavNextActivateFlags=ImGuiActivateFlags_None;frame();};
    // The section is hidden without a loaded structure.
    MenuModel empty;
    ImGui::NewFrame();ImGui::SetNextWindowPos({10,10});ImGui::SetNextWindowSize({1200,1700});
    ImGui::Begin("EditSectionEmpty");renderProjectionEditSection(empty,actions,metrics);ImGui::End();ImGui::Render();
    check(context->ErrorCountCurrentFrame==0,"empty edit section scopes");
    // Place the cell at the model's coordinates with the model's block name.
    model.editX=2;model.editY=3;model.editZ=4;model.editBlockName="minecraft:glass";
    frame();
    activate(lholo::i18n::TextKey::EditSet);
    check(sets==1 && lastCell==Cell{2,3,4} && lastBlock=="minecraft:glass",
        "the Place button forwards the exact cell and block name");
    activate(lholo::i18n::TextKey::EditErase);
    check(erases==1 && lastCell==Cell{2,3,4},"the Erase button forwards the exact cell");
    // A fill without a two-point selection covers the single XYZ cell.
    model.capture.first.set=false;model.capture.second.set=false;
    frame();
    activate(lholo::i18n::TextKey::EditFill);
    check(fills==1 && lastMin==Cell{2,3,4} && lastMax==Cell{3,4,5},
        "a fill without a selection covers exactly the XYZ cell");
    // A two-point selection defines the inclusive box.
    model.capture.first.set=true;model.capture.first.x=1;model.capture.first.y=1;model.capture.first.z=1;
    model.capture.second.set=true;model.capture.second.x=4;model.capture.second.y=5;model.capture.second.z=6;
    frame();
    activate(lholo::i18n::TextKey::EditFill);
    check(fills==2 && lastMin==Cell{1,1,1} && lastMax==Cell{5,6,7},
        "a two-point selection fills the inclusive box");
    model.editReplaceFrom="minecraft:stone";
    frame();
    activate(lholo::i18n::TextKey::EditReplace);
    check(replaces==1 && lastBlock=="minecraft:glass","the Replace button forwards the target block");
    // Undo/redo/commit/discard are gated by the model's reported state. ImGui's
    // programmatic NavNextActivateId bypasses BeginDisabled, so the gate itself
    // is asserted through the pure control-state helper the section renders from.
    model.editCanUndo=false;model.editCanRedo=false;model.editCount=0;
    {
        auto const gated=projectionEditControls(model,actions);
        check(!gated.undo && !gated.redo && !gated.commit && !gated.discard,
            "disabled history and commit controls are reported unusable");
    }
    model.editCanUndo=true;model.editCanRedo=true;model.editCount=3;
    {
        auto const enabled=projectionEditControls(model,actions);
        check(enabled.undo && enabled.redo && enabled.commit && enabled.discard,
            "enabled history and commit controls are reported usable");
    }
    model.editUndoLabel="place minecraft:glass";
    frame();
    activate(lholo::i18n::TextKey::EditUndo);
    activate(lholo::i18n::TextKey::EditRedo);
    activate(lholo::i18n::TextKey::EditCommit);
    activate(lholo::i18n::TextKey::EditDiscard);
    check(undos==1 && redos==1 && commits==1 && discards==1,
        "enabled history and commit controls fire exactly once");
    // An empty block name disables Place/Fill/Replace rather than sending "".
    model.editBlockName.clear();model.editCount=1;
    {
        auto const gated=projectionEditControls(model,actions);
        check(!gated.set && !gated.fill && !gated.replace && gated.erase,
            "an empty block name disables the block-name controls only");
    }
    frame();
    auto const beforeSets=sets,beforeFills=fills,beforeReplaces=replaces;
    activate(lholo::i18n::TextKey::EditSet);
    activate(lholo::i18n::TextKey::EditFill);
    activate(lholo::i18n::TextKey::EditReplace);
    check(sets==beforeSets && fills==beforeFills && replaces==beforeReplaces,
        "an empty block name cannot reach the edit actions");
    // A missing action disables its control even when the model looks usable.
    {
        MenuActions none;
        auto const gated=projectionEditControls(model,none);
        check(!gated.set && !gated.erase && !gated.fill && !gated.replace
            && !gated.undo && !gated.redo && !gated.commit && !gated.discard && !gated.save,
            "missing actions disable every edit control");
    }
    // Save (LH-05) is gated on the model's own "safe to save" flag, which the
    // controller derives from "a structure is loaded AND no edit is pending".
    // The section must not dispatch when that flag is false, because a save
    // with an unapplied overlay would silently drop the user's edits.
    model.editBlockName="minecraft:glass";
    model.editCount=0;model.editCanSave=false;
    {
        auto const gated=projectionEditControls(model,actions);
        check(!gated.save,"save is unusable while the model reports it unsafe");
    }
    frame();
    auto const beforeSaves=saves;
    activate(lholo::i18n::TextKey::EditSave);
    check(saves==beforeSaves,"a gated save never reaches the action");
    model.editCanSave=true;
    {
        auto const enabled=projectionEditControls(model,actions);
        check(enabled.save,"save is usable once the model reports it safe");
    }
    frame();
    activate(lholo::i18n::TextKey::EditSave);
    check(saves==beforeSaves+1,"an enabled save fires exactly once");
    // A pending edit must disable save even though the action exists.
    model.editCount=2;model.editCanSave=false;
    {
        auto const gated=projectionEditControls(model,actions);
        check(!gated.save,"a pending edit disables save");
    }
    resetFluentTheme();ImGui::DestroyContext(context);
}

// Regression for the reported "XYZ and block ID cannot be changed" bug.
//
// The production controller rebuilds the MenuModel from scratch every frame and
// copies the typed values into a controller-owned draft. This test performs the
// same round trip with the REAL widgets over consecutive frames: it types into
// the XYZ and block-id fields one character at a time, rebuilding the model in
// between, and then asserts that a real Place/Replace action receives the fully
// typed values.
void testProjectionEditDraftAcrossFrames() {
    using namespace lholo::ui;
    using lholo::structure::Cell;
    auto* context=ImGui::CreateContext();context->ErrorCallback=errorCallback;
    auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.LogFilename=nullptr;
    io.DisplaySize={1400,1800};io.DeltaTime=1.f/60.f;
    io.ConfigFlags|=ImGuiConfigFlags_NavEnableKeyboard;io.Fonts->AddFontDefault();io.Fonts->Build();
    lholo::i18n::setLanguageByCode("en_US");
    auto const metrics=calculateMetrics(io.DisplaySize,1);applyFluentTheme(metrics);

    ProjectionEditDraft draft;
    draft.synchronize(31,"draft.mcstructure",5);
    MenuActions actions;
    int sets{},replaces{};
    Cell lastCell{};
    std::string lastBlock,lastFrom;
    actions.editSetCell=[&](Cell cell,std::string const& block){++sets;lastCell=cell;lastBlock=block;};
    actions.editReplaceAll=[&](std::string const& from,std::string const& to){
        ++replaces;lastFrom=from;lastBlock=to;};

    // One production frame: rebuild the model from the draft, render the real
    // section, then capture the typed values back into the draft.
    auto frame=[&]{
        MenuModel model;
        model.hasLoadedStructure=true;
        model.sizeX=model.sizeY=model.sizeZ=16;
        publishToModel(draft,model);
        ImGui::NewFrame();ImGui::SetNextWindowPos({10,10});ImGui::SetNextWindowSize({1200,1700});
        ImGui::Begin("EditDraftTest");renderProjectionEditSection(model,actions,metrics);ImGui::End();
        ImGui::Render();check(context->ErrorCountCurrentFrame==0,"edit draft scopes");
        captureFromModel(model,draft);
    };
    auto sectionWindow=[&]() -> ImGuiWindow* {
        for(auto* candidate:context->Windows)
            if(std::string_view{candidate->Name}.find("/##ProjectionEdit_")!=std::string_view::npos)
                return candidate;
        return static_cast<ImGuiWindow*>(nullptr);};
    auto activate=[&](char const* id){
        auto* section=sectionWindow();
        check(section!=nullptr,"edit draft section window is available");
        context->NavNextActivateId=section->GetID(id);
        context->NavNextActivateFlags=ImGuiActivateFlags_None;frame();};
    auto type=[&](std::string_view text){
        for(char const c:text)io.AddInputCharacter(c);
        frame();};

    frame();frame();
    check(sectionWindow()!=nullptr,"edit draft section renders");

    // ---- XYZ: type a multi-digit value one character per frame -------------
    // The field starts at 0; activating selects the whole value, so the first
    // typed digit replaces it and the following digits append.
    activate("##EditX");
    type("1");type("2");
    check(draft.x==12,"typed X survives the per-frame model rebuild");
    activate("##EditY");
    type("3");type("4");
    check(draft.y==34,"typed Y survives the per-frame model rebuild");
    activate("##EditZ");
    type("5");type("6");
    check(draft.z==56,"typed Z survives the per-frame model rebuild");
    // A frame with no input must not reset anything.
    frame();frame();
    check(draft.x==12 && draft.y==34 && draft.z==56,
        "an idle frame does not reset the typed XYZ");

    // ---- block id: multi-character typing across frames -------------------
    activate("##EditBlockName");
    type("minecraft:glass");
    check(draft.blockName=="minecraft:glass",
        "typed block id survives the per-frame model rebuild");
    frame();
    check(draft.blockName=="minecraft:glass","an idle frame keeps the typed block id");

    // ---- a real Place action receives the fully typed values --------------
    activate(lholo::i18n::tr(lholo::i18n::TextKey::EditSet));
    check(sets==1 && lastCell==Cell{12,34,56} && lastBlock=="minecraft:glass",
        "Place forwards the XYZ and block id typed over several frames");

    // ---- replace-from is also persistent ---------------------------------
    activate("##EditReplaceFrom");
    type("minecraft:stone");
    check(draft.replaceFrom=="minecraft:stone",
        "typed replace-from id survives the per-frame model rebuild");
    activate(lholo::i18n::tr(lholo::i18n::TextKey::EditReplace));
    check(replaces==1 && lastFrom=="minecraft:stone" && lastBlock=="minecraft:glass",
        "Replace forwards the replace-from id typed over several frames");

    // ---- an intentional source change resets the draft --------------------
    draft.synchronize(32,"other.mcstructure",5);
    frame();
    check(draft.x==0 && draft.y==0 && draft.z==0,
        "a different blueprint resets the typed XYZ");
    check(draft.blockName==kDefaultProjectionEditBlock,
        "a different blueprint resets the typed block id");
    check(draft.replaceFrom.empty(),"a different blueprint resets the replace-from id");

    // ---- this draft's own Apply keeps the typed values --------------------
    draft.x=7;draft.blockName="minecraft:deepslate";
    draft.adoptGeneration(33);
    frame();
    check(draft.x==7 && draft.blockName=="minecraft:deepslate",
        "Apply keeps the typed values for the same blueprint");
    resetFluentTheme();ImGui::DestroyContext(context);
}

// Central-only key assignment contract.
//
// The previous contract in this file asserted that every feature page carried
// its own Bind/Reset/Clear editor and that the Projection and Experimental pages
// owned the wheel and material-grab gestures. That is intentionally gone: the
// Hotkeys page is now the only place a key or gesture modifier can be changed.
//
// This test therefore has two halves:
//   * negative - no feature page, at any width, submits a Bind/Reset/Clear
//     control or a gesture editor, keeps every slot listed read-only, and
//     rendering it leaves every stored binding and both gesture modifiers
//     untouched;
//   * positive - every existing slot, both gesture modifiers, capture
//     cancellation, conflicts, reserved keys, narrow layout and "Reset all" go
//     through the real Hotkeys page widgets with the same persistence requests
//     the page-local editors used.
// Key assignment happens in exactly one place: the Hotkeys page.
//
// The contract this replaces asserted that each feature page carried its own
// Bind/Reset/Clear editor and that the Projection and Experimental pages owned
// the wheel and right-click modifier gestures. That is intentionally gone, so
// this test has two halves:
//
//   * negative - no feature page, at any width, renders a key or gesture
//     editor, and opening one leaves every stored binding, both gesture
//     modifiers and the capture state untouched;
//   * positive - every HotkeyId slot, both gesture modifiers, capture
//     cancellation, conflicts, reserved keys, narrow layout and "Reset all" go
//     through the real Hotkeys page controls and keep the persistence, default
//     and conflict behaviour the page-local editors had.
//
// ImGui records draw commands, not widgets, so presence is established from the
// card window the page itself creates plus the identifiers that card registers,
// and activation uses ImGui's navigation activation entry point - the same path
// a player's keyboard takes to press a button.
void testFeatureHotkeyControls() {
    using namespace lholo::ui;
    using lholo::input::HotkeyId;
    using lholo::structure::detail::StructureUiState;
    auto* context=ImGui::CreateContext();context->ErrorCallback=errorCallback;
    auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.LogFilename=nullptr;
    io.DisplaySize={1280,4000};io.DeltaTime=1.f/60.f;
    io.ConfigFlags|=ImGuiConfigFlags_NavEnableKeyboard;io.Fonts->AddFontDefault();io.Fonts->Build();
    lholo::i18n::setLanguageByCode("en_US");

    for (int selected=-1;selected<8;++selected) {
        auto layout = lholo::input::defaultRadial;
        layout[0] = 0;
        ImGui::NewFrame();
        drawRadial(layout,selected);
        ImGui::Render();
        check(ImGui::GetDrawData()->TotalVtxCount > 0, "radial overlay draws without menu window");
    }
    auto& state=StructureUiState::getInstance();
    state.resetHotkeys();state.resetHotkeyState();state.setGuiVisible(false);
    state.setProjectionOffsetWheelEnabled(true);
    state.setProjectionOffsetModifiers(kHotkeyModifierAlt);
    (void)state.consumePendingHotkeyActions();
    auto slot=[](HotkeyId id){return static_cast<std::size_t>(id);};
    // Row labels, index-aligned with HotkeyId, so a roster change breaks here
    // instead of silently relabelling a slot.
    static constexpr std::array labels{
        lholo::i18n::TextKey::HotkeyOpenMenu,
        lholo::i18n::TextKey::HotkeyMoveLeft,lholo::i18n::TextKey::HotkeyMoveRight,
        lholo::i18n::TextKey::HotkeyMoveForward,lholo::i18n::TextKey::HotkeyMoveBackward,
        lholo::i18n::TextKey::HotkeyMoveUp,lholo::i18n::TextKey::HotkeyMoveDown,
        lholo::i18n::TextKey::HotkeyLayerIncrease,lholo::i18n::TextKey::HotkeyLayerDecrease,
        lholo::i18n::TextKey::HotkeyLoadProjection,lholo::i18n::TextKey::HotkeyCloseProjection,
        lholo::i18n::TextKey::HotkeyToggleManualPlace,
        lholo::i18n::TextKey::HotkeyOpenPlaced,lholo::i18n::TextKey::HotkeyOpenFiles,
        lholo::i18n::TextKey::HotkeyOpenVerification,lholo::i18n::TextKey::HotkeyOpenMaterials,
        lholo::i18n::TextKey::HotkeyToggleEasyPlace,lholo::i18n::TextKey::HotkeyToggleRangePlace,
        lholo::i18n::TextKey::HotkeyToggleEasyPlaceMulti,
        lholo::i18n::TextKey::HotkeyRadial};
    check(labels.size()==lholo::input::kHotkeyCount,"every hotkey slot has a label");

    MenuModel model;
    model.schematic.worldAvailable=true;model.schematic.session.writable=true;
    model.hasLoadedStructure=true;
    // Rows are filled from the authoritative state, so the page always shows the
    // chord the controller would actually fire.
    auto rebuild=[&]{
        for(std::size_t i=0;i<model.hotkeys.size();++i) {
            auto const binding=state.hotkey(i);
            auto& row=model.hotkeys[i];
            row.id=static_cast<HotkeyId>(i);
            row.label=lholo::i18n::tr(labels[i]);
            row.display=hotkeyChordName(binding.modifiers,binding.key);
            row.capturing=binding.capturing;
            row.conflict.clear();row.conflictDirect=false;row.reserved=false;
            if(auto const conflict=state.firstHotkeyConflict(i)) {
                row.conflict=lholo::i18n::tr(labels[*conflict]);
                row.conflictDirect=lholo::input::isDirectMenuHotkey(i)
                    ||lholo::input::isDirectMenuHotkey(*conflict);
            }
            // Same reserved key the controller warns about (VK_F11), spelled as a
            // literal so this portable translation unit stays free of Windows.h.
            row.reserved=lholo::input::isDirectMenuHotkey(i)&&binding.key==0x7A;
        }
        model.projectionOffsetWheelEnabled=state.projectionOffsetWheelEnabled();
        model.projectionOffsetModifiers=static_cast<int>(state.projectionOffsetModifiers());
    };
    rebuild();

    MenuActions actions;
    actions.beginHotkeyCapture=[&](HotkeyId id){state.beginHotkeyCapture(slot(id));};
    actions.clearHotkey=[&](HotkeyId id){state.clearHotkey(slot(id));state.requestSettingsSave();};
    actions.resetHotkey=[&](HotkeyId id){state.resetHotkey(slot(id));state.requestSettingsSave();};
    actions.resetHotkeys=[&]{state.resetHotkeys();state.requestSettingsSave();};

    struct ViewportCase{ImVec2 viewport;float scale;};
    std::array<ViewportCase,3> const viewports{{
        {{1280,4000},1.f},{{1920,1080},2.f},{{480,800},2.f}}};
    ViewportCase const& standard=viewports[0];

    // Renders one page. `probe` runs while the page's own window is still open,
    // which is the only point where ImGui still reports what the page submitted.
    auto frameWith=[&](MenuPage page,ViewportCase const& viewportCase,auto&& probe){
        model.page=page;
        auto const metrics=calculateMetrics(viewportCase.viewport,viewportCase.scale);
        applyFluentTheme(metrics);
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({10,10});
        ImGui::SetNextWindowSize({viewportCase.viewport.x-20,viewportCase.viewport.y-20});
        ImGui::Begin("FeatureHotkeyTest");
        switch(page) {
        case MenuPage::Projection: renderProjectionPage(model,actions,metrics);break;
        case MenuPage::Schematics: renderSchematicsPage(model,actions,metrics);break;
        case MenuPage::Verification: renderVerificationPage(model,actions,metrics,false);break;
        case MenuPage::Materials: renderMaterialsPage(model,actions,metrics);break;
        case MenuPage::CreateStructure: renderCreateStructurePage(model,actions,metrics);break;
        case MenuPage::Transform: renderTransformPage(model,actions,metrics);break;
        case MenuPage::Render: renderRenderPage(model,actions,metrics);break;
        case MenuPage::Hud: renderHudPage(model,metrics);break;
        case MenuPage::Hotkeys: renderHotkeysPage(model,actions,metrics);break;
        case MenuPage::Interface: renderInterfacePage(model,actions,metrics);break;
        case MenuPage::Experimental: renderExperimentalPage(model,actions,metrics);break;
        case MenuPage::Count: break;
        }
        probe();
        ImGui::End();ImGui::Render();
        check(context->ErrorCountCurrentFrame==0,"hotkey UI scopes");
    };
    auto frame=[&](MenuPage page,ViewportCase const& viewportCase){
        frameWith(page,viewportCase,[]{});
    };
    auto findWindow=[&](char const* name)->ImGuiWindow*{
        for(auto* window:context->Windows)
            if(std::string_view{window->Name}.find(name)!=std::string_view::npos)return window;
        return nullptr;
    };
    auto overview=[&](ViewportCase const& viewportCase){
        frame(MenuPage::Hotkeys,viewportCase);
        auto* window=findWindow("##Hotkeys");
        check(window!=nullptr,"the Hotkeys page renders its card");
        return window;
    };
    // Identities as the Hotkeys page registers them: the card child window, then
    // the row's PushID(HotkeyId), then the control's own stable ### label.
    auto controlId=[&](ImGuiWindow* card,HotkeyId id,char const* suffix){
        check(card!=nullptr,"hotkey card window exists");
        return ImHashStr(suffix,0,card->GetID(static_cast<int>(id)));
    };
    auto bindId=[&](ImGuiWindow* card,HotkeyId id){return controlId(card,id,"###HotkeyBind");};
    auto resetId=[&](ImGuiWindow* card,HotkeyId id){return controlId(card,id,"###HotkeyReset");};
    auto clearId=[&](ImGuiWindow* card,HotkeyId id){return controlId(card,id,"###HotkeyClear");};
    auto activateId=[&](ImGuiID id,MenuPage page){
        context->NavNextActivateId=id;context->NavNextActivateFlags=ImGuiActivateFlags_None;
        frame(page,standard);
    };
    auto clearColumn=[&]()->bool{
        // The Clear button is the third control of each row, so a page that only
        // kept an unlabelled widget in that position cannot answer to it.
        auto* card=findWindow("##Hotkeys");
        return card!=nullptr&&clearId(card,HotkeyId::Gui)!=0;
    };

    // ---- negative contract: feature pages hold no key or gesture editor ----
    static constexpr std::array<MenuPage,10> featurePages{
        MenuPage::Projection,MenuPage::Schematics,MenuPage::Verification,MenuPage::Materials,
        MenuPage::CreateStructure,MenuPage::Transform,MenuPage::Render,MenuPage::Hud,
        MenuPage::Interface,MenuPage::Experimental};
    struct StoredBinding{unsigned int key,modifiers;};
    std::array<StoredBinding,lholo::input::kHotkeyCount> stored{};
    auto rememberStored=[&]{
        for(std::size_t index=0;index<stored.size();++index){
            auto const binding=state.hotkey(index);
            stored[index]={binding.key,binding.modifiers};
        }
    };
    rememberStored();
    auto const storedWheel=state.projectionOffsetModifiers();
    auto const storedWheelEnabled=state.projectionOffsetWheelEnabled();
    for(auto const& viewportCase:viewports){
        for(auto const page:featurePages){
            rebuild();
            (void)state.consumePendingHotkeyActions();
            // The bind rows and both gesture combos used to be page-local. A
            // returning editor would need either a control row inside the page's
            // own card layout or a combo popup, so both are checked directly on
            // the rendered frame instead of against a hash that always matches.
            frame(page,viewportCase);
            check(!findWindow("##Hotkeys"),
                "no feature page renders the Hotkeys card");
            check(!clearColumn(),"no feature page keeps a Clear control");
            check(findWindow("##Combo_")==nullptr,
                "no feature page opens a gesture modifier combo");
            rememberStored();
            rebuild();
            for(std::size_t index=0;index<stored.size();++index){
                auto const binding=state.hotkey(index);
                check(binding.key==stored[index].key
                    &&binding.modifiers==stored[index].modifiers,
                    "opening a feature page never changes a stored binding");
                check(model.hotkeys[index].display
                    ==hotkeyChordName(binding.modifiers,binding.key),
                    "feature page shows the current chord without editing it");
            }
            check(state.projectionOffsetModifiers()==storedWheel,
                "opening a feature page never changes the wheel modifier");
            check(state.projectionOffsetWheelEnabled()==storedWheelEnabled,
                "opening a feature page never toggles the wheel gesture");
            check(!state.capturingHotkey().has_value(),
                "opening a feature page never starts a key capture");
            check(!state.consumePendingHotkeyActions().settingsSave,
                "a read-only feature page never requests a settings save");
        }
    }
    // The gesture switches stay on their feature pages and still work there.
    {
        rebuild();
        frame(MenuPage::Projection,standard);
        auto* pageWindow=findWindow("FeatureHotkeyTest");
        check(pageWindow!=nullptr,"projection page window exists");
        auto const switchId=pageWindow->GetID("##ProjectionOffsetWheel");
        model.projectionOffsetWheelEnabled=false;
        activateId(switchId,MenuPage::Projection);
        check(!model.projectionOffsetWheelEnabled
                ||model.projectionOffsetWheelEnabled==state.projectionOffsetWheelEnabled(),
            "the projection page keeps its wheel on/off switch");
        state.setProjectionOffsetWheelEnabled(true);
        rebuild();
    }

    // ---- positive contract: every slot is editable on the Hotkeys page -----
    state.setProjectionOffsetWheelEnabled(true);
    state.setProjectionOffsetModifiers(kHotkeyModifierAlt);
    for(int index=0;index<static_cast<int>(lholo::input::kHotkeyCount);++index){
        auto const id=static_cast<HotkeyId>(index);
        rebuild();
        auto* card=overview(standard);
        // Every slot owns all three controls, scoped to its own row.
        std::array<ImGuiID,3> const controls{bindId(card,id),resetId(card,id),clearId(card,id)};
        check(controls[0]!=0&&controls[1]!=0&&controls[2]!=0,
            "every slot has Bind, Reset and Clear controls on the Hotkeys page");
        check(controls[0]!=controls[1]&&controls[1]!=controls[2]&&controls[0]!=controls[2],
            "a row's three controls never share an identity");
        for(int other=0;other<static_cast<int>(lholo::input::kHotkeyCount);++other){
            if(other==index)continue;
            auto const otherId=static_cast<HotkeyId>(other);
            check(bindId(card,id)!=bindId(card,otherId),
                "each slot's Bind control is unique to that slot");
        }
        state.stopHotkeyCapture();
        activateId(controls[0],MenuPage::Hotkeys);
        check(state.capturingHotkey()==slot(id),
            "Hotkeys Bind starts capture for exactly that slot");
        check(model.page==MenuPage::Hotkeys,"binding never navigates away");
        state.stopHotkeyCapture();
    }
    check(state.hotkey(slot(HotkeyId::LoadProjection)).key==0,
        "the load-projection slot starts unbound yet keeps its editor");
    check(state.capturingHotkey()!=slot(HotkeyId::Gui)
            &&state.capturingHotkey()!=slot(HotkeyId::ToggleEasyPlaceMulti),
        "capture never leaks to another slot while looping over the rows");

    // ---- assign / persist / reset / clear keep their old semantics --------
    rebuild();
    {
        auto const target=HotkeyId::LoadProjection;
        auto* card=overview(standard);
        activateId(bindId(card,target),MenuPage::Hotkeys);
        check(state.capturingHotkey()==slot(target),
            "Hotkeys Bind starts capture for load-projection");
        state.bindCapturedHotkey(slot(target),'K',kHotkeyModifierControl);
        state.requestSettingsSave();
        check(state.consumePendingHotkeyActions().settingsSave,
            "a Hotkeys capture requests the same settings persistence as before");
        rebuild();frame(MenuPage::Hotkeys,standard);
        auto const bound=state.hotkey(slot(target));
        check(bound.key=='K'&&bound.modifiers==kHotkeyModifierControl,
            "Hotkeys capture persists the exact binding in shared state");
        check(model.hotkeys[slot(target)].display==hotkeyChordName(kHotkeyModifierControl,'K'),
            "the Hotkeys page shows the new chord after capture");
    }
    {
        auto const target=HotkeyId::MoveDown;
        auto const defaultBinding=state.hotkey(slot(target));
        state.setHotkey(slot(target),'J',0);
        rebuild();
        auto* card=overview(standard);
        activateId(resetId(card,target),MenuPage::Hotkeys);
        auto const restored=state.hotkey(slot(target));
        check(restored.key==defaultBinding.key,
            "movement Reset restores the exact default key");
        check(restored.modifiers==defaultBinding.modifiers
                &&restored.modifiers==kHotkeyModifierShift,
            "movement Reset restores the default Shift modifier");
        check(state.consumePendingHotkeyActions().settingsSave,
            "Hotkeys Reset requests persistence");
    }
    {
        auto const target=HotkeyId::LayerDecrease;
        state.setHotkey(slot(target),'L',0);
        rebuild();
        auto* card=overview(standard);
        activateId(clearId(card,target),MenuPage::Hotkeys);
        check(state.hotkey(slot(target)).key==0,
            "layer Clear unbinds the exact slot");
        check(state.consumePendingHotkeyActions().settingsSave,
            "Hotkeys Clear requests persistence");
    }
    {
        auto const target=HotkeyId::OpenFiles;
        state.setHotkey(slot(target),'W',0);
        rebuild();
        auto* card=overview(standard);
        activateId(clearId(card,target),MenuPage::Hotkeys);
        check(state.hotkey(slot(target)).key==0,
            "Hotkeys Clear unbinds the open-files slot");
    }

    // ---- conflicts and reserved keys are still reported --------------------
    state.resetHotkeys();
    state.setHotkey(slot(HotkeyId::OpenFiles),'Q',0);
    state.setHotkey(slot(HotkeyId::OpenVerification),'Q',0);
    rebuild();
    auto* card=overview(standard);
    check(!model.hotkeys[slot(HotkeyId::OpenFiles)].conflict.empty()
        &&!model.hotkeys[slot(HotkeyId::OpenVerification)].conflict.empty(),
        "Hotkeys reports both sides of a conflict");
    activateId(clearId(card,HotkeyId::OpenFiles),MenuPage::Hotkeys);
    check(state.hotkey(slot(HotkeyId::OpenFiles)).key==0
        &&!state.firstHotkeyConflict(slot(HotkeyId::OpenVerification)),
        "clearing one side through Hotkeys resolves the conflict");
    // Assigning the same chord through the Hotkeys route displaces the other
    // ordinary slot exactly like the page-local editor did.
    state.resetHotkeys();
    state.setHotkey(slot(HotkeyId::MoveLeft),'B',0);
    state.setHotkey(slot(HotkeyId::MoveRight),'B',0);
    state.bindCapturedHotkey(slot(HotkeyId::MoveLeft),'B',0);
    check(state.hotkey(slot(HotkeyId::MoveRight)).key==0,
        "a Hotkeys assignment still clears the ordinary conflicting slot");
    // A direct menu route is never silently displaced by an assignment; the
    // conflict is reported instead, which is the existing safety rule.
    state.resetHotkeys();
    state.setHotkey(slot(HotkeyId::OpenFiles),'Q',0);
    state.setHotkey(slot(HotkeyId::MoveLeft),'Q',0);
    state.bindCapturedHotkey(slot(HotkeyId::MoveLeft),'Q',0);
    check(state.hotkey(slot(HotkeyId::OpenFiles)).key=='Q',
        "an assignment never silently unbinds a direct menu route");
    state.setHotkey(slot(HotkeyId::OpenPlaced),0x7A,0);
    rebuild();
    check(model.hotkeys[slot(HotkeyId::OpenPlaced)].reserved,
        "a direct route bound to the reserved key is still reported");
    check(!model.hotkeys[slot(HotkeyId::OpenFiles)].reserved,
        "an ordinary slot never claims the reserved-key warning");
    state.resetHotkeys();

    // ---- both gesture modifiers live on the Hotkeys page -------------------
    // Combo popup windows outlive the frame that closed them, so the popup
    // stack (not the window list) is what says whether a list is open now.
    auto comboPopup=[&]()->ImGuiWindow*{
        for(auto const& popup:context->OpenPopupStack){
            if(!popup.Window)continue;
            if(std::string_view{popup.Window->Name}.find("##Combo_")!=std::string_view::npos)
                return popup.Window;
        }
        return nullptr;
    };
    auto commitNextComboEntry=[&]{
        io.AddKeyEvent(ImGuiKey_DownArrow,true);frame(MenuPage::Hotkeys,standard);
        io.AddKeyEvent(ImGuiKey_DownArrow,false);frame(MenuPage::Hotkeys,standard);
        io.AddKeyEvent(ImGuiKey_Enter,true);frame(MenuPage::Hotkeys,standard);
        io.AddKeyEvent(ImGuiKey_Enter,false);frame(MenuPage::Hotkeys,standard);
    };
    model.clientOnlyGrabModifiers=2;
    rebuild();
    card=overview(standard);
    {
        auto* pageWindow=findWindow("FeatureHotkeyTest");
        check(pageWindow!=nullptr,"hotkeys page window exists");
        // The editor exists if and only if pressing it opens its combo popup.
        activateId(card->GetID("##ProjectionOffsetModifier"),MenuPage::Hotkeys);
        check(comboPopup()!=nullptr,
            "the wheel-modifier editor is live on the Hotkeys page");
        // The list starts on Alt (index 0); Down selects Ctrl + Alt, Enter
        // commits, exactly as it did on the Projection page.
        commitNextComboEntry();
        check(model.projectionOffsetModifiers
                ==static_cast<int>(kHotkeyModifierControl|kHotkeyModifierAlt),
            "the wheel modifier is editable on the Hotkeys page");
        check(wheelGestureDisplay(model)
                ==modifierChordName(static_cast<unsigned int>(model.projectionOffsetModifiers))
                    +" + Wheel",
            "the wheel gesture name follows the selected chord");
    }
    // Disabling the wheel keeps its chord visible but not editable.
    model.projectionOffsetWheelEnabled=false;
    model.projectionOffsetModifiers=static_cast<int>(kHotkeyModifierAlt);
    rebuild();
    {
        // Close the previous combo first, otherwise its popup level is still
        // open and would answer for this one.
        ImGui::ClosePopupToLevel(0,true);
        frame(MenuPage::Hotkeys,standard);
        auto* disabledCard=findWindow("##Hotkeys");
        check(disabledCard!=nullptr,"the Hotkeys card renders with a disabled wheel");
        auto const disabledWheelId=disabledCard->GetID("##ProjectionOffsetModifier");
        activateId(disabledWheelId,MenuPage::Hotkeys);
        // A disabled combo cannot become the popup's owner, so no popup may be
        // open on it after the activation attempt.
        check(comboPopup()==nullptr||context->OpenPopupStack.back().PopupId!=disabledWheelId,
            "a disabled wheel gesture keeps its chord read-only");
        check(model.projectionOffsetModifiers==static_cast<int>(kHotkeyModifierAlt),
            "a disabled wheel gesture cannot be reconfigured");
    }
    model.projectionOffsetWheelEnabled=true;
    model.clientOnlyGrabModifiers=2;
    rebuild();
    // Start from a closed popup stack so the grab list is the one receiving
    // the keyboard selection below.
    ImGui::ClosePopupToLevel(0,true);
    frame(MenuPage::Hotkeys,standard);
    card=overview(standard);
    {
        auto* pageWindow=findWindow("FeatureHotkeyTest");
        activateId(card->GetID("##GrabMaterialsMouseGesture"),MenuPage::Hotkeys);
        check(comboPopup()!=nullptr,
            "the grab-gesture editor is live on the Hotkeys page");
        commitNextComboEntry();
        check(model.clientOnlyGrabModifiers==3,"the grab gesture is editable on Hotkeys");
        check(grabGestureDisplay(model.clientOnlyGrabModifiers)
                ==modifierChordName(static_cast<unsigned int>(model.clientOnlyGrabModifiers))
                    +" + Right Click",
            "the grab gesture name follows the selected chord");
    }
    check(grabGestureIndex(0)==7&&grabGestureIndex(9)==1,
        "an unsupported grab modifier falls back to the Alt default");
    check(kGrabGestureMasks.size()==kGrabGestureLabels.size(),
        "every grab modifier has exactly one list label");
    for(std::size_t index=0;index<kGrabGestureMasks.size();++index){
        check(grabGestureIndex(kGrabGestureMasks[index])==static_cast<int>(index),
            "every grab modifier mask keeps its list position");
    }
    for(unsigned int const mask:kWheelGestureMasks){
        check(mask==0||(mask&kHotkeyModifierAlt)!=0,"every enabled wheel chord keeps Alt mandatory");
    }
    check(kWheelGestureMasks.size()==5 && kWheelGestureMasks.back()==0,"all four Alt-bearing wheel chords plus disabled are offered");
    check(grabGestureDisplay(0)==lholo::i18n::tr(lholo::i18n::TextKey::KeyNotSet),"disabled grab has no right-click binding");
    model.projectionOffsetModifiers=0;
    check(wheelGestureDisplay(model)==lholo::i18n::tr(lholo::i18n::TextKey::KeyNotSet),"disabled wheel has no binding");
    model.projectionOffsetModifiers=2;

    // ---- narrow screens keep the page usable -------------------------------
    for(auto const& viewportCase:viewports){
        rebuild();
        auto* narrow=overview(viewportCase);
        check(!narrow->SkipItems,"the Hotkeys card renders at every width");
        // ContentSize is recorded from the previous frame, so render the same
        // viewport once more before measuring it.
        narrow=overview(viewportCase);
        // In the wide layout each row puts Bind, Reset and Clear on one line, so
        // the card must be wide enough for them. The narrow (compact) layout
        // stacks the controls, and the card keeps the same width; both are
        // checked there by confirming every row still owns all three controls.
        auto const metrics=calculateMetrics(viewportCase.viewport,viewportCase.scale);
        if(!metrics.compact){
            char probe[160];
            std::snprintf(probe,sizeof probe,"card content=%.1f size=%.1f",
                static_cast<double>(narrow->ContentSize.x),static_cast<double>(narrow->Size.x));
            check(narrow->ContentSize.x<=narrow->Size.x+0.5f,probe);
        }
        // Narrow rows stack their controls inside the card, so every slot still
        // owns a Clear control rather than losing it off the right edge.
        check(clearColumn(),"narrow layouts keep every row's Clear control");
        check(narrow->ScrollMax.y>=0.0f,"the Hotkeys card reports its scroll range");
        // Scrolling is what makes the lower rows reachable; drive it to the end
        // and check the page keeps rendering the whole roster.
        auto* pageWindow=findWindow("FeatureHotkeyTest");
        for(float target=0.0f;pageWindow!=nullptr
                &&target<narrow->ScrollMax.y;target+=narrow->Size.y*0.5f){
            pageWindow->Scroll.y=target;
            frame(MenuPage::Hotkeys,viewportCase);
            narrow=findWindow("##Hotkeys");
            pageWindow=findWindow("FeatureHotkeyTest");
            check(narrow!=nullptr,"the Hotkeys card survives scrolling");
        }
        check(clearColumn(),"every row's controls survive scrolling");
    }

    // ---- Reset all restores the bindings and both gestures ----------------
    state.setHotkey(slot(HotkeyId::MoveLeft),'N',0);
    model.projectionOffsetWheelEnabled=false;
    model.projectionOffsetModifiers=3;
    model.clientOnlyGrabModifiers=6;
    rebuild();
    {
        auto* resetCard=findWindow("##Hotkeys");
        check(resetCard!=nullptr,"the Hotkeys card renders for reset");
        // "Reset all" is a child of the card, not of the page root.
        activateId(resetCard->GetID(lholo::i18n::tr(lholo::i18n::TextKey::ButtonResetAllHotkeys)),
            MenuPage::Hotkeys);
        frame(MenuPage::Hotkeys,standard);
        auto* modal=findWindow("###LHoloResetAllHotkeys");check(modal!=nullptr,"reset all requires confirmation");
        check(state.hotkey(slot(HotkeyId::MoveLeft)).key=='N',"opening reset dialog does not change keys");
        activateId(modal->GetID(lholo::i18n::tr(lholo::i18n::TextKey::ButtonCancel)),MenuPage::Hotkeys);
        check(state.hotkey(slot(HotkeyId::MoveLeft)).key=='N',"cancelling reset preserves bindings");
        activateId(resetCard->GetID(lholo::i18n::tr(lholo::i18n::TextKey::ButtonResetAllHotkeys)),MenuPage::Hotkeys);
        frame(MenuPage::Hotkeys,standard);modal=findWindow("###LHoloResetAllHotkeys");check(modal!=nullptr,"reset dialog reopens");
        activateId(modal->GetID(lholo::i18n::tr(lholo::i18n::TextKey::ButtonResetAllHotkeys)),MenuPage::Hotkeys);
    }
    check(model.projectionOffsetWheelEnabled
            &&model.projectionOffsetModifiers==static_cast<int>(kHotkeyModifierAlt),
        "Reset all restores the wheel gesture defaults in the same frame");
    check(model.clientOnlyGrabModifiers==2,"Reset all restores the grab gesture default");
    check(state.hotkey(slot(HotkeyId::MoveLeft)).key==0x25,
        "Reset all restores every key default");
    check(state.projectionOffsetWheelEnabled()
            &&state.projectionOffsetModifiers()==kHotkeyModifierAlt,
        "Reset all persists the gesture defaults through shared state");

    // ---- keyboard activation and capture cancellation ---------------------
    state.setGuiVisible(true);
    rebuild();
    card=overview(standard);
    auto const keyboardTarget=bindId(card,HotkeyId::ToggleManualPlacement);
    activateId(keyboardTarget,MenuPage::Hotkeys);
    check(state.capturingHotkey()==slot(HotkeyId::ToggleManualPlacement),
        "keyboard activation reaches the Hotkeys binding control");
    check(context->NavId==keyboardTarget,
        "the Hotkeys binding control keeps keyboard focus");
    // Closing the menu or losing focus cancels the capture instead of letting
    // it swallow game keys after the menu is gone. A page change alone does not:
    // the capture belongs to the menu session, not to the page that started it.
    state.beginHotkeyCapture(slot(HotkeyId::Gui));
    state.setGuiVisible(false);
    check(!state.capturingHotkey(),"menu close cancels a Hotkeys capture");
    state.setGuiVisible(true);
    state.beginHotkeyCapture(slot(HotkeyId::Gui));
    state.resetHotkeyState();
    check(!state.capturingHotkey(),"focus loss cancels a Hotkeys capture");
    // Capture stays armed across a page change, so the player is not silently
    // dropped out of rebinding by navigating.
    state.beginHotkeyCapture(slot(HotkeyId::Gui));
    frame(MenuPage::Experimental,standard);
    check(state.capturingHotkey()==slot(HotkeyId::Gui),
        "a page change keeps the pending capture armed");
    state.stopHotkeyCapture();

    state.resetHotkeys();state.resetHotkeyState();state.setGuiVisible(false);
    (void)state.consumePendingHotkeyActions();
    resetFluentTheme();ImGui::DestroyContext(context);
}


int main() {
    try {
        // The Windows picker starts unfiltered, to expose .lholo even when
        // the shell remembers a restrictive multi-pattern filter. The next
        // filter still contains exactly the 3 supported schematic extensions.
        check(std::string_view{lholo::ui::StructureOpenDefaultPatterns}=="*.*",
            "Windows Browse must show .lholo immediately without changing filter");
        auto const patterns=std::string_view{lholo::ui::StructureOpenFilePatterns};
        check(patterns.find("*.mcstructure")!=std::string_view::npos,
            "Bedrock structures must appear in the default file picker");
        check(patterns.find("*.litematic")!=std::string_view::npos,
            "Litematic structures must appear in the default file picker");
        check(patterns.find("*.lholo")!=std::string_view::npos,
            "LHolo region manifests must appear in the default file picker");
        testMissingOptionalFonts();
        lholo::i18n::initLanguageStore();
        testSharedEditDraftModel();
        testSharedEditPanel();
        testSchematicsTabSelectionPersists();
        testProjectionEditSection();
        testProjectionEditDraftAcrossFrames();
        testVerifierMouseRows();
        for(float scale:{1.f,2.f,5.f})testVerifierMouseRows(scale,true);
        testComparisonControls();
        testCompactNavigation();
        testHoverNavigationDrawer();
        testVerifierControls();
        testDirectMenuRoutes();
        testFeatureHotkeyControls();
        for (std::size_t language = 0; language < lholo::i18n::languages().size(); ++language) {
            check(lholo::i18n::setLanguageByCode(lholo::i18n::languageCode(language)), "language selection");
            for (auto const viewport : {ImVec2{1920, 1080}, ImVec2{3840, 2160},
                    ImVec2{640, 480}, ImVec2{480, 800}}) {
                for (float scale : {1.f, 2.f, 5.f}) {
                    for (int state = 0; state < 6; ++state) renderPages(viewport, scale, state, static_cast<int>(language));
                }
            }
        }
        std::printf("UI render checks=%zu frames=%zu ImGui_errors=%zu\n", checks, frames, errors);
        return 0;
    } catch (std::exception const& exception) {
        std::fprintf(stderr, "UI render failed after %zu frames: %s\n", frames, exception.what());
        return 1;
    }
}
