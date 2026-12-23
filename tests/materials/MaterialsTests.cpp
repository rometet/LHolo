#include "structure/StructureUiState.h"
#include "structure/MaterialGrabRules.h"
#include "ui/MaterialsPage.h"
#include "ui/MenuPages.h"
#include "i18n/LanguageStore.h"
#include <imgui_internal.h>
#include <atomic>
#include <array>
#include <cstdio>
#include <fstream>
#include <thread>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

namespace {
std::size_t checks{};
void check(bool ok,char const* message) {++checks;if(!ok)throw std::runtime_error(message);}
using namespace lholo::structure::detail;
std::vector<MaterialRequirement> fixture() {
    return {{"石",{},"minecraft:stone","minecraft:stone",128,64,"body:item:stone|item=stone"},
        {"同じ名前",{},"state_a","item_a",32,64,"body:state_a|item=item_a"},
        {"同じ名前",{},"state_b","item_b",16,64,"body:state_b|item=item_b"},
        {"水",{},"minecraft:water",{},8,64,"liquid:water|item="}};
}
std::string read(std::filesystem::path const& path) {std::ifstream stream(path,std::ios::binary);return {std::istreambuf_iterator<char>(stream),{}};}
// Replay acknowledged batches with split sources and changing hand counts.
// Every round rebuilds the destination list exactly as a fresh inventory read.
void testGrabPacking() {
    for(int cap : {1,16,64}) for(int initial : {0,1,cap-1}) {
        for(int need=1;need<=2*cap+1;++need) {
            std::vector<GrabBatchSource> sources;
            for(int amount : {1,cap/2,cap,1,cap,cap/4}) {
                if(amount) sources.push_back({int(sources.size()),"a",amount,cap});
            }
            std::array<int,5> counts{initial};
            int remaining=need;
            for(int round=0;remaining && round<20;++round) {
                std::vector<GrabBatchDestination> slots;
                for(int i=0;i<5;++i) {
                    GrabBatchDestination dest{i,counts[i],counts[i] ? cap : 64,{}};
                    if(counts[i])for(auto const& source:sources)dest.compatibleSources.push_back(source.slot);
                    slots.push_back(dest);
                }
                auto plan=planGrabBatchWithMerges({{"a",static_cast<std::uint64_t>(remaining)}},sources,slots);
                check(!plan.empty(),"batch makes progress while space and sources remain");
                bool usedSrc[6]{}, usedDest[5]{};
                for(auto const& move:plan) {
                    auto& source=sources.at(move.sourceSlot);
                    auto& count=counts.at(move.destinationSlot);
                    check(!usedSrc[move.sourceSlot] && !usedDest[move.destinationSlot],
                        "each confirmed action owns distinct slots");
                    usedSrc[move.sourceSlot]=usedDest[move.destinationSlot]=true;
                    check(move.beforeCount==count && move.amount>0 && move.amount<=remaining
                        && move.amount<=source.amount && count+move.amount<=cap,"bounded exact transfer");
                    source.amount-=move.amount;
                    count+=move.amount;
                    remaining-=move.amount;
                }
            }
            check(remaining==0,"all requested items transferred");
            int total=initial+need;
            for(int count:counts) {
                check(count==std::min(cap,total),"all earlier stacks full before new stack");
                total-=count;
            }
        }
    }
}
void testMaterialGrabRules() {
    testGrabPacking();
    auto req=fixture();
    req.push_back({"double stone",{},"minecraft:stone_stairs","minecraft:stone",32,64,"extra"});
    auto budget=computeGrabBudget(req,{{"minecraft:stone",100},{"item_a",12},{"item_b",64}},true);
    check(budget.size()==2 && budget.at("minecraft:stone")==60
        && budget.at("item_a")==20,"aggregate duplicated item identities then subtract held amounts");
    check(grabAmountForSlot(budget,"minecraft:stone",64)==60,"exact partial stack");
    check(grabAmountForSlot(budget,"item_a",64)==20,"different requirement only");
    check(grabAmountForSlot(budget,"item_b",64)==0,"already met never extracted");
    check(grabAmountForSlot(budget,"minecraft:stone",1)==1,"single item count cap");
    check(grabAmountForSlot(budget,"minecraft:stone",0)==0,"empty source skipped");
    // The same missing material can be collected from multiple distinct
    // server-acknowledged stacks. Recalculate from the confirmed inventory
    // after each receipt; never exceed the schematic requirement.
    auto afterFirst=computeGrabBudget(req,{{"minecraft:stone",124}},true);
    check(afterFirst.at("minecraft:stone")==36,"remaining after first 24-item stack");
    check(grabAmountForSlot(afterFirst,"minecraft:stone",64)==36,"second stack limited to remainder");
    auto afterSecond=computeGrabBudget(req,{{"minecraft:stone",160}},true);
    check(!afterSecond.contains("minecraft:stone"),"budget closes after fulfilled across stacks");
    check(computeGrabBudget(req,{},false).empty(),"malformed carried NBT fails closed");
    req.push_back({"unknown",{},"no-item","",999,64,"unknown"});
    check(!computeGrabBudget(req,{},true).contains(""),"unknown item never collected");
    // A single request contains multiple independent source -> empty slot
    // actions. The remaining schematic budget is shared across all actions.
    auto batched=planGrabBatch(
        {{"minecraft:stone",130},{"item_a",15}},
        {
            {0,"minecraft:stone",64},
            {1,"minecraft:stone",64},
            {2,"minecraft:stone",64},
            {3,"item_a",32},
            {4,"minecraft:stone",64}
        },
        {0,1,2,3,4}
    );
    check(batched.size()==4,"four material moves planned in one request");
    check(batched[0].amount==64 && batched[1].amount==64
        && batched[2].amount==2 && batched[3].amount==15,
        "bulk plan respects remaining materials across source stacks");
    check(batched[0].sourceSlot==0 && batched[1].sourceSlot==1
        && batched[2].sourceSlot==2 && batched[3].sourceSlot==3,
        "one action per authenticated source slot");
    check(batched[0].destinationSlot==0 && batched[1].destinationSlot==1
        && batched[2].destinationSlot==2 && batched[3].destinationSlot==3,
        "each transfer gets a unique empty destination");
    check(planGrabBatch({{"a",300}},
        {{2,"a",64},{2,"a",64},{3,"a",64}},
        {4,4,5}).size()==2,
        "duplicate source and destination slots are not double-used");
    check(planGrabBatch({{"a",128}},
        {{2,"a",64},{3,"a",64}}, {1,2},1).size()==1,
        "server action cap limits each packet");
    check(planGrabBatch({{"a",128}},{{2,"a",64}}, {},36).empty(),
        "full player inventory sends no transfer");
    check(planGrabBatch({{"a",128}},
        {{-1,"a",64},{108,"a",64}}, {0,1}).empty(),
        "invalid source slots are rejected");
    check(planGrabBatch({{"a",128}},{{2,"a",64}},
        {-1,36}).empty(),"invalid destination slots are rejected");
    check(planGrabBatch({{"a",1}},
        {{2,"a",64}}, {0})[0].amount==1,
        "never exceed one missing item");
    auto merge=planGrabBatchWithMerges({{"a",80},{"b",8}},
        {{0,"a",64},{1,"a",32},{2,"b",16}},
        {{0,0,64,{}},{1,60,64,{0,1}},{2,12,16,{2}}});
    check(merge.size()==2 && merge[0].destinationSlot==1 && merge[0].amount==4
        && merge[0].beforeCount==60 && merge[1].destinationSlot==2 && merge[1].amount==4,
        "merge phase completes before allocating empty slots");
    auto partialBatch=planGrabBatchWithMerges({{"a",64}},{{0,"a",16},{1,"a",16},{2,"a",32}},{{0,0,64,{}},{1,0,64,{}},{2,0,64,{}}});
    check(partialBatch.size()==1 && partialBatch[0].amount==32 && partialBatch[0].sourceSlot==2,"one partial new stack before next confirmed merge");
    auto mixed=planGrabBatchWithMerges({{"a",80},{"b",64},{"c",16}},
        {{0,"a",64},{1,"a",4},{2,"b",1},{3,"b",64},{4,"c",16,16}},
        {{0,0,64,{}},{1,60,64,{0,1}},{2,0,64,{}},{3,0,64,{}}});
    check(mixed.size()==3 && mixed[0].sourceSlot==1 && mixed[0].destinationSlot==1
        && mixed[0].beforeCount==60 && mixed[0].amount==4
        && mixed[1].sourceSlot==3 && mixed[1].amount==64 && mixed[1].destinationSlot==0
        && mixed[2].sourceSlot==4 && mixed[2].destinationSlot==2,
        "merge A before allocating B and C, never allocate a second A before receipt");
    auto restricted=planGrabBatchWithMerges({{"a",60}},{{0,"a",64},{1,"a",3},{2,"a",32}},
        {{0,20,64,{1,2}},{1,0,64,{}}});
    check(restricted.size()==1 && restricted[0].sourceSlot==2 && restricted[0].amount==32,
        "larger incompatible stack cannot displace a compatible merge");
    auto priority=planGrabBatch({{"a",4},{"b",64}},{{0,"a",2},{1,"b",64},{2,"a",4}},{0});
    check(priority.size()==1 && priority[0].sourceSlot==2 && priority[0].amount==4,
        "ranking preserves material priority on a nearly full bar");
    check(canContinueGrab(11,11,false,true) && !canContinueGrab(0,0,false,true)
        && !canContinueGrab(11,12,false,true) && !canContinueGrab(11,11,true,true)
        && !canContinueGrab(11,11,false,false),"only verified same-thread nonrecursive receipt may continue");
    check(grabUserDataEquivalent({},std::string(10,'\0'))
        && !grabUserDataEquivalent({},std::string(10,'x'))
        && !grabUserDataEquivalent({},std::string(2,'\0')),
        "normalize only empty protocol metadata encoding");
    check(planGrabBatchWithMerges({{"a",32}},{{0,"a",16,16},{1,"a",16,16}},{{0,0,64,{}},{1,0,64,{}}}).size()==2,
        "native 16-stack limit preserves full-stack batching");
    auto full=planGrabBatchWithMerges({{"a",32}},{{0,"a",64}},
        {{0,63,64,{0}},{1,20,64,{}},{2,64,64,{0}}});
    check(full.size()==1 && full[0].amount==1 && full[0].destinationSlot==0,
        "full inventory still fills compatible partial stacks only");
    check(planGrabBatchWithMerges({{"a",3}},{{0,"a",64}},
        {{1,5,64,{}}}).empty(),"incompatible metadata never merges");
    check(grabReceiptCountMatches(60,4,64) && !grabReceiptCountMatches(60,4,4)
        && !grabReceiptCountMatches(60,4,63) && !grabReceiptCountMatches(250,10,4),
        "acknowledgement must report final total, not transfer delta");

}
void testState() {
    auto& state=StructureUiState::getInstance();state.clearMaterials();auto const token=state.materialListToken();
    check(state.publishMaterialList(fixture(),{64,32,4,std::nullopt},101,"fixture.mcstructure",token),"initial publication");
    auto const first=state.materialListView();
    check(first && first->requirements.size()==4,"complete immutable snapshot");
    check(first->shortage(0)==64 && first->shortage(1)==0 && !first->shortage(3),"known/unknown shortage");
    check(state.replaceMaterialHudSnapshot(fixture(),{64,32,4,0}),"HUD fixture");auto const hud=state.materialHudView();
    check(state.setMaterialIgnored(first->scope,first->requirements[1].key,true),"ignore exact identity");
    auto const ignored=state.materialListView();
    check(ignored->isIgnored(1) && !ignored->isIgnored(2),"same display name preserves state/item keys");
    check(first->ignored.empty(),"captured old snapshot immutable");
    check(!state.materialHudView() && hud && hud->ready,"ignore retires the acquisition view without mutating the old snapshot");
    auto summary=summarizeMaterials(*ignored);
    check(summary.original==184 && summary.working==152 && summary.excluded==32 && summary.excludedKinds==1 && summary.unknownKinds==1,"honest original/working totals");
    check(!ignored->matches(1,MaterialFilter::Shortage) && ignored->matches(1,MaterialFilter::Ignored),"ignored excluded from shortages");
    check(!ignored->matches(3,MaterialFilter::Shortage),"unknown is not zero");
    check(!state.setMaterialIgnored({102,token},first->requirements[0].key,true),"wrong generation rejected");
    check(!state.setMaterialIgnored(first->scope,"same display name",true),"display name not key");
    check(state.setMaterialListAvailability(first->scope,{0,4,16,std::nullopt}),"tick inventory publication");
    check(state.materialListView()->isIgnored(1),"availability retains ignore");
    check(state.clearMaterialIgnored(first->scope) && state.materialListView()->ignored.empty(),"restore all");
    check(state.setMaterialIgnored(first->scope,first->requirements[0].key,true),"re-ignore");
    check(state.setMaterialIgnored(first->scope,first->requirements[0].key,false),"single restore");
    state.clearMaterials();auto const nextToken=state.materialListToken();
    check(!state.publishMaterialList(fixture(),{},101,"old",token),"stale async publication rejected");
    check(state.publishMaterialList(fixture(),{},102,"next",nextToken),"next generation");
    check(state.materialListView()->ignored.empty() && !state.setMaterialIgnored(first->scope,first->requirements[0].key,true),"old actions cannot affect next generation");
    state.resetWorldSession();check(!state.materialListView(),"world reset retires list");
    check(state.publishMaterialList(fixture(),{64,32,4,std::nullopt},103,"再読込.mcstructure",state.materialListToken()),"new world snapshot");
}
void testMultiplierView() {
    using namespace lholo::ui;
    using namespace lholo::structure::material_rules;
    auto& state=StructureUiState::getInstance();state.clearMaterials();
    check(state.publishMaterialList(fixture(),{64,32,4,std::nullopt},110,"倍率.mcstructure",state.materialListToken()),"multiplier fixture");
    auto const published=state.materialListView();
    MaterialsViewState view;
    view.update(published);
    check(view.multiplier==1 && view.cached==published,"identity multiplier reuses the published snapshot");
    check(view.summary.original==184,"unscaled original total");
    // 128 stone + 32 + 16 + 8 water = 184; x3 = 552.
    view.multiplier=3;view.update(published);
    check(view.cached!=published,"scaled view owns its own snapshot");
    check(view.cached->requirements[0].count==384 && view.summary.original==552,"requirements and totals scale");
    check(view.cached->available==published->available,"carried counts are not scaled");
    check(view.cached->shortage(0)==320,"shortage is scaled requirement minus real inventory");
    check(!view.cached->shortage(3),"unknown carried stays unknown after scaling");
    // A multiplier change must not retire the session work selection.
    check(state.setMaterialIgnored(published->scope,published->requirements[1].key,true),"ignore before scaling");
    auto const ignored=state.materialListView();
    view.update(ignored);
    check(view.cached->isIgnored(1),"ignore survives a multiplier change");
    check(view.summary.excluded==96,"excluded total is scaled too");
    // A different structure retires the selection, exactly like the unscaled view.
    check(state.publishMaterialList(fixture(),{64,32,4,std::nullopt},111,"別.mcstructure",state.materialListToken()),"next structure");
    view.update(state.materialListView());
    check(view.filter==MaterialFilter::All,"new structure resets the filter");
    // Rejected edits keep the previous multiplier.
    view.multiplier=0;view.update(state.materialListView());
    check(view.cachedMultiplier==1,"an inadmissible multiplier falls back to the identity");
    view.multiplier=9999;view.update(state.materialListView());
    check(view.cachedMultiplier==9999 && view.cached->requirements[0].count==128*9999,"maximum multiplier applies");
    // Leave the shared state exactly as testState() left it: the export fixture
    // below reads the published snapshot.
    check(state.publishMaterialList(fixture(),{64,32,4,std::nullopt},103,"再読込.mcstructure",state.materialListToken()),"restore export fixture");
}
lholo::io::MaterialExportRequest request() {
    lholo::io::MaterialExportRequest value;
    value.snapshot=StructureUiState::getInstance().materialListView();value.filter=MaterialFilter::All;
    value.names={"日本語\t欄\n改行\"引用\"","=SUM(1,2)","同名","水"};value.capturedAt="fixture UTC";return value;
}
void waitForExport(lholo::io::MaterialExportJob& job) {
    auto const deadline=std::chrono::steady_clock::now()+std::chrono::seconds{10};
    while(job.poll().phase==lholo::io::MaterialExportPhase::Saving) {
        if(std::chrono::steady_clock::now()>deadline)throw std::runtime_error("fixture export deadline");
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
}
void testExport(std::filesystem::path const& dir) {
    using namespace lholo::io;
    auto path=dir/L"日本語の材料.tsv";auto captured=request();writeMaterialTsv(path,captured);auto bytes=read(path);
    check(bytes.starts_with("\xEF\xBB\xBF"),"UTF-8 BOM");
    check(bytes.find("日本語\t欄\n改行\"\"引用\"\"")!=std::string::npos,"TSV multiline/tab/quotes");
    check(bytes.find("\"'=SUM(1,2)\"")!=std::string::npos,"spreadsheet formula escaped");
    check(bytes.find("\"liquid:water|item=\"\t\"minecraft:water\"\t\"\"\t8\t\t\tfalse\t8")!=std::string::npos,"unknown counts empty, not zero");
    check(bytes.find("original_total\t184")!=std::string::npos && bytes.find("generation\t103")!=std::string::npos,"original totals and generation metadata");
    // JE-compatible bodies route through the same request.format on the real
    // atomic writer; the body rules themselves are covered by LHoloMaterialJePortTests.
    for (auto const format : {lholo::io::MaterialExportFormat::JeCsv,lholo::io::MaterialExportFormat::JeJson}) {
        auto je=request();je.format=format;
        auto const jePath=dir/(format==lholo::io::MaterialExportFormat::JeCsv?L"je-materials.csv":L"je-materials.json");
        check(writeMaterialTsv(jePath,je),"JE export writes through the atomic path");
        auto const jeBytes=read(jePath);
        if(format==lholo::io::MaterialExportFormat::JeCsv) {
            check(jeBytes.starts_with("\xEF\xBB\xBFitem,aux,label,total,missing,wrong_block,wrong_state,unknown,available,to_gather\r\n"),
                "JE CSV header matches the upstream column set");
            check(jeBytes.find("\"'=SUM(1,2)\"")!=std::string::npos,"JE CSV prefixes the formula label with an apostrophe inside the quoted cell");
            check(jeBytes.find("\"日本語\t欄\n改行\"\"引用\"\"\"")!=std::string::npos,"JE CSV keeps normal Japanese text and doubles quotes without a guard");
            check(jeBytes.ends_with("\r\n"),"JE CSV uses CRLF records");
        } else {
            check(jeBytes.starts_with("[\n") && jeBytes.ends_with("]\n"),"JE JSON uses the array envelope");
            check(jeBytes.find("\"label\": \"=SUM(1,2)\"")!=std::string::npos,"JE JSON quotes the formula label");
            check(jeBytes.find("\"label\": \"日本語欄改行\\\"引用\\\"\"")!=std::string::npos,"JE JSON keeps the original label text");
            check(jeBytes.find("'=SUM")==std::string::npos,"JE JSON never gains the CSV apostrophe guard");
            check(jeBytes.find("item\\t")==std::string::npos,"JE JSON leaves no TSV cells");
        }
    }
    // Regression: JE bodies must honour request.filter instead of always
    // rendering the All selection. The copied snapshot carries the fixture
    // availability so stone/item_b are short and item_a is met.
    for (auto const format : {lholo::io::MaterialExportFormat::JeCsv,lholo::io::MaterialExportFormat::JeJson}) {
        auto base=request();
        auto snapshot=std::make_shared<MaterialListSnapshot>(*base.snapshot);
        snapshot->available={64,32,4,std::nullopt};
        auto shortage=base;shortage.snapshot=snapshot;shortage.format=format;shortage.filter=MaterialFilter::Shortage;
        auto const shortagePath=dir/(format==lholo::io::MaterialExportFormat::JeCsv?L"je-shortage.csv":L"je-shortage.json");
        check(writeMaterialTsv(shortagePath,shortage),"JE shortage export writes");
        auto const shortageBytes=read(shortagePath);
        check(shortageBytes.find("minecraft:stone")!=std::string::npos && shortageBytes.find("item_b")!=std::string::npos,
            "JE shortage keeps stone and item_b");
        check(shortageBytes.find("item_a")==std::string::npos && shortageBytes.find("minecraft:water")==std::string::npos,
            "JE shortage drops met item_a and unknown water");
        auto ignoredSnapshot=std::make_shared<MaterialListSnapshot>(*snapshot);
        ignoredSnapshot->ignored.insert("body:state_a|item=item_a");
        auto ignored=base;ignored.snapshot=ignoredSnapshot;ignored.format=format;ignored.filter=MaterialFilter::Ignored;
        auto const ignoredPath=dir/(format==lholo::io::MaterialExportFormat::JeCsv?L"je-ignored.csv":L"je-ignored.json");
        check(writeMaterialTsv(ignoredPath,ignored),"JE ignored export writes");
        auto const ignoredBytes=read(ignoredPath);
        check(ignoredBytes.find("item_a")!=std::string::npos && ignoredBytes.find("minecraft:stone")==std::string::npos
            && ignoredBytes.find("item_b")==std::string::npos && ignoredBytes.find("minecraft:water")==std::string::npos,
            "JE ignored exports only the explicitly ignored row");
        auto all=ignored;all.filter=MaterialFilter::All;
        auto const allPath=dir/(format==lholo::io::MaterialExportFormat::JeCsv?L"je-all-ignored.csv":L"je-all-ignored.json");
        check(writeMaterialTsv(allPath,all),"JE all export writes");
        check(read(allPath).find("item_a")==std::string::npos,"JE default all still excludes ignored rows");
    }
    MaterialExportJob job;std::atomic_bool release{};auto const owner=std::this_thread::get_id();std::thread::id worker;
    check(job.start(captured,[&](auto const&){worker=std::this_thread::get_id();while(!release.load())std::this_thread::yield();return std::optional{path};}),"start worker");
    check(job.poll().phase==MaterialExportPhase::Saving && !job.start(captured,[](auto const&){return std::optional<std::filesystem::path>{};}),"poll nonblocking and no duplicate job");
    auto& state=StructureUiState::getInstance();state.clearMaterials();release=true;waitForExport(job);
    check(job.poll().phase==MaterialExportPhase::Saved && job.poll().source==captured.snapshot->source && worker!=owner && read(path)==bytes,"click-time immutable snapshot survives reload; worker owns disk");
    check(job.start(captured,[](auto const&){return std::optional<std::filesystem::path>{};}),"cancel fixture");waitForExport(job);
    check(job.poll().phase==MaterialExportPhase::Cancelled && read(path)==bytes,"cancel writes nothing");
    check(job.start(captured,[&](auto const&){return std::optional{dir/"absent"/"cannot.tsv"};}),"failure fixture");waitForExport(job);
    check(job.poll().phase==MaterialExportPhase::Failed && !job.poll().destination.empty() && !job.poll().error.empty(),"failure retains destination and error");
    check(job.closeAndDrain(std::chrono::milliseconds{0}) && !job.poll().accepting,"completed export drain closes admission");
    auto cancellation=std::make_shared<MaterialExportCancellation>();cancellation->cancel();
    check(!writeMaterialTsv(path,captured,cancellation) && read(path)==bytes,"pre-cancelled writer preserves existing file");
    check(!writeMaterialTsv(dir/"pre-cancel-no-file.tsv",captured,cancellation)
        && !std::filesystem::exists(dir/"pre-cancel-no-file.tsv"),"pre-cancelled writer creates no output");
    auto const original=read(path);auto invalid=captured;invalid.names.clear();bool failed{};
    try{writeMaterialTsv(path,invalid);}catch(...){failed=true;}
    check(failed && read(path)==original,"invalid output does not truncate existing file");
    auto locked=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    check(locked!=INVALID_HANDLE_VALUE,"fixture destination locked");failed=false;
    auto replacement=captured;replacement.names[0]="different snapshot";
    try{writeMaterialTsv(path,replacement);}catch(...){failed=true;}
    CloseHandle(locked);check(failed && read(path)==original,"failed atomic replacement preserves original bytes");
    for(auto const& entry:std::filesystem::directory_iterator(dir))check(!entry.path().filename().native().starts_with(L".lholo-output-"),"failure cleans staged output");
    captured.filter=MaterialFilter::Shortage;writeMaterialTsv(dir/"shortage.tsv",captured);
    check(read(dir/"shortage.tsv").find("liquid:water")==std::string::npos,"export respects current filter");
}
void testUi() {
    using namespace lholo::ui;auto& state=StructureUiState::getInstance();state.clearMaterials();
    check(state.publishMaterialList(fixture(),{64,32,4,std::nullopt},104,"UI fixture",state.materialListToken()),"UI live-owner fixture");
    auto* context=ImGui::CreateContext();auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.LogFilename=nullptr;
    io.DisplaySize={1400,2400};io.DeltaTime=1.f/60.f;io.ConfigFlags|=ImGuiConfigFlags_NavEnableKeyboard;
    io.Fonts->AddFontDefault();check(io.Fonts->Build(),"UI font");lholo::i18n::setLanguageByCode("en_US");
    MenuModel model;model.hasLoadedStructure=true;model.materialsView=std::make_shared<MaterialsViewState>();
    MenuActions actions;int exports{};actions.ignoreMaterial=[&](auto scope,auto const& key,bool value){check(state.setMaterialIgnored(scope,key,value),"UI ignore connected");};
    actions.clearIgnoredMaterials=[&](auto scope){check(state.clearMaterialIgnored(scope),"UI restore connected");};
    actions.exportMaterials=[&](auto value){++exports;
        // The export must describe exactly what the table shows: the view's
        // scaled snapshot (identical to the publication at multiplier 1).
        check(value.snapshot==model.materialsView->cached,"UI exports the rendered snapshot");
        check(value.filter==model.materialsView->filter,"UI exports the visible filter");};
    actions.requestMaterials=[]{};auto const metrics=calculateMetrics(io.DisplaySize,1);applyFluentTheme(metrics);
    bool filePage{};
    auto frame=[&]{model.materialList=state.materialListView();ImGui::NewFrame();ImGui::SetNextWindowPos({10,10});ImGui::SetNextWindowSize({1200,2300});
        ImGui::Begin("MaterialsTests");if(filePage)renderProjectionPage(model,actions,metrics);else renderMaterialsPage(model,actions,metrics);ImGui::End();ImGui::Render();check(context->ErrorCountCurrentFrame==0,"ImGui diagnostics");};
    frame();frame();auto* window=ImGui::FindWindowByName("MaterialsTests");check(window!=nullptr,"UI window");
    auto activate=[&](lholo::i18n::TextKey key){context->NavNextActivateId=window->GetID(lholo::i18n::tr(key));frame();};
    activate(lholo::i18n::TextKey::MaterialsShortage);check(model.materialsView->filter==MaterialFilter::Shortage && model.materialsView->visible.size()==2,"shortage radio real action");
    auto checkShortage=[&]{std::uint64_t total{};std::size_t kinds{};auto const& snap=*model.materialsView->cached;
        for(std::size_t i=0;i<snap.requirements.size();++i)if(!snap.isIgnored(i))if(auto n=snap.shortage(i);n&&*n){total=materialSum(total,*n);++kinds;}
        check(model.materialsView->knownShortage==total&&model.materialsView->shortageKinds==kinds,"visible shortage summary uses actual known, non-ignored inventory");};
    checkShortage();
    auto& presentation=*model.materialsView;
    auto priorRows=presentation.visible;
    presentation.shortageFirst=true;frame();
    check(presentation.presentationRows.size()==priorRows.size(),"sort retains all filtered rows");
    auto const& sorted=presentation.presentationRows;
    check(sorted.size()<2||presentation.cached->shortage(sorted.front())>=presentation.cached->shortage(sorted.back()),"shortage sort descends");
    std::snprintf(presentation.search.data(),presentation.search.size(),"no_such_material_fixture");frame();
    check(presentation.presentationRows.empty()&&presentation.visible==priorRows,"screen search leaves export filter unchanged");
    presentation.search.fill(0);presentation.shortageFirst=false;frame();
    presentation.sortColumn=MaterialSort::Total;presentation.sortDescending=false;frame();
    check(presentation.presentationRows.size()<2 || presentation.cached->requirements[presentation.presentationRows.front()].count<=presentation.cached->requirements[presentation.presentationRows.back()].count,"column sort ascending");
    presentation.sortDescending=true;frame();
    activate(lholo::i18n::TextKey::MaterialsExport);check(exports==1,"export button real action");
    activate(lholo::i18n::TextKey::MaterialsAll);
    ImGuiWindow* card{};
    for(auto* w:context->Windows)
        if(w->Active && std::string_view(w->Name).find("/##Materials_")!=std::string_view::npos
            && std::string_view(w->Name).find("MaterialsWorkTable")==std::string_view::npos){card=w;break;}
    check(card!=nullptr,"original material card restored");
    auto* table=context->Tables.GetByKey(card->GetID("##MaterialsWorkTable"));
    check(table && table->InnerWindow && table->ColumnsCount==5,"original five-column material table");
    auto const tableSeed=table->ID;auto const snapshot=state.materialListView();
    auto const identity=std::to_string(snapshot->scope.generation)+":"+std::to_string(snapshot->scope.token)+":"+snapshot->requirements[0].key;
    auto const rowSeed=ImHashStr(identity.c_str(),0,tableSeed);
    context->NavNextActivateId=ImHashStr("##MaterialIgnored",0,rowSeed);frame();frame();
    check(state.materialListView()->isIgnored(0),"checkbox through production state operation");
    checkShortage();
    activate(lholo::i18n::TextKey::MaterialsIgnored);check(model.materialsView->visible.size()==1,"ignored filter");
    activate(lholo::i18n::TextKey::MaterialsRestore);frame();check(state.materialListView()->ignored.empty(),"restore button real action");
    model.materialExport.accepting=false;frame();
    auto const stoppedExports=exports;activate(lholo::i18n::TextKey::MaterialsExport);
    check(exports==stoppedExports,"closed lifecycle gate disables production export button");
    model.materialExport.accepting=true;
    auto huge=std::make_shared<MaterialListSnapshot>(*state.materialListView());huge->requirements.clear();huge->available.clear();
    for(int i=0;i<50000;++i)huge->requirements.push_back({"large",{},"block_"+std::to_string(i),"item",1,64,"key_"+std::to_string(i)});
    check(state.publishMaterialList(huge->requirements,{},105,"large",state.materialListToken()),"large result");
    auto const oldCheckbox=ImHashStr("##MaterialIgnored",0,rowSeed);
    context->NavNextActivateId=oldCheckbox;frame();frame();check(state.materialListView()->ignored.empty(),"old generation navigation ID cannot ignore a new material");
    auto const rebuilds=model.materialsView->rebuilds;frame();
    check(model.materialsView->rebuilds==rebuilds && model.materialsView->visible.size()==50000 && model.materialsView->drawnRows<100,"50000 rows cached and clipped");
    // The multiplier input is a real ImGui widget: drive it through the same
    // production page and verify the committed value reaches the rendered view
    // and the export request. A rejected value must leave the previous one.
    check(state.publishMaterialList(fixture(),{64,32,4,std::nullopt},106,"multiplier UI",state.materialListToken()),"multiplier UI fixture");
    frame();
    auto* multiplierInput=ImGui::FindWindowByName("MaterialsTests");
    check(multiplierInput!=nullptr,"multiplier host window");
    auto const inputId=window->GetID("##MaterialMultiplier");
    context->NavNextActivateId=inputId;frame();frame();
    check(ImGui::GetActiveID()==inputId,"multiplier input takes keyboard focus");
    // Type "3" then Enter: the production handler parses and commits it.
    io.AddInputCharacter('3');io.AddKeyEvent(ImGuiKey_Enter,true);frame();
    io.AddKeyEvent(ImGuiKey_Enter,false);frame();frame();
    check(model.materialsView->multiplier==3,"typed multiplier committed through the real widget");
    check(model.materialsView->cached && model.materialsView->cached->requirements[0].count==384,
        "committed multiplier reaches the rendered snapshot");
    checkShortage();
    auto const scaledExports=exports;activate(lholo::i18n::TextKey::MaterialsExport);
    check(exports==scaledExports+1,"export button still works while scaled");
    // A rejected edit (0) must not change the committed multiplier.
    context->NavNextActivateId=inputId;frame();frame();
    io.AddInputCharacter('0');io.AddKeyEvent(ImGuiKey_Enter,true);frame();
    io.AddKeyEvent(ImGuiKey_Enter,false);frame();frame();
    check(model.materialsView->multiplier==3,"rejected multiplier keeps the previous value");
    // The typed text must survive the per-frame page rebuild: type a multi-digit
    // value one character per frame and commit it with Enter.
    context->NavNextActivateId=inputId;frame();frame();
    io.AddInputCharacter('1');frame();
    io.AddInputCharacter('2');frame();
    check(std::string_view{model.materialsView->multiplierText.data()}=="12",
        "multi-digit multiplier text survives the per-frame page rebuild");
    io.AddKeyEvent(ImGuiKey_Enter,true);frame();
    io.AddKeyEvent(ImGuiKey_Enter,false);frame();frame();
    check(model.materialsView->multiplier==12,"multi-digit multiplier committed through the real widget");
    check(model.materialsView->cached->requirements[0].count==128*12,
        "multi-digit multiplier reaches the rendered snapshot");
    // Clicking away (deactivation) also commits, so the field is not an
    // Enter-only control. Activating another widget moves the focus.
    context->NavNextActivateId=inputId;frame();frame();
    io.AddInputCharacter('4');frame();
    activate(lholo::i18n::TextKey::MaterialsShortage);
    check(model.materialsView->multiplier==4,"deactivating the field commits the typed multiplier");
    activate(lholo::i18n::TextKey::MaterialsAll);
    // The +/- controls use the same admissible range as the text field.
    auto const stepId=window->GetID("-##MaterialMultiplierStep");
    context->NavNextActivateId=stepId;frame();frame();
    check(model.materialsView->multiplier==3,"the minus control steps the multiplier down");
    auto const plusId=window->GetID("+##MaterialMultiplierStep");
    context->NavNextActivateId=plusId;frame();frame();
    check(model.materialsView->multiplier==4,"the plus control steps the multiplier up");
    // The applied value and its scope are stated on the page, so the multiplier
    // is never mistaken for also scaling the HUD or the placement report.
    check(lholo::i18n::tr(lholo::i18n::TextKey::MaterialsMultiplierScopeHud)!=std::string_view{},
        "the multiplier scope is labelled");
    check(lholo::i18n::tr(lholo::i18n::TextKey::MaterialsMultiplierScopePlacement)!=std::string_view{},
        "the placement-report scope is labelled");
    model.materialsView->multiplier=1;frame();
    check(model.materialsView->cached->requirements[0].count==128,"returning to 1 restores the unscaled view");
    filePage=true;model.page=MenuPage::Projection;frame();frame();
    ImGuiWindow* fileCard{};for(auto* candidate:context->Windows)if(std::string_view(candidate->Name).find("/##ProjectionFile_")!=std::string_view::npos){fileCard=candidate;break;}
    check(fileCard!=nullptr,"file card");context->NavNextActivateId=fileCard->GetID(lholo::i18n::tr(lholo::i18n::TextKey::MaterialListTitle));frame();
    check(model.page==MenuPage::Materials && !model.materialPopupRequested,"legacy materials button reaches functional work page");
    resetFluentTheme();ImGui::DestroyContext(context);
}
}
int main(int argc,char** argv) {
    try {lholo::i18n::initLanguageStore();auto dir=std::filesystem::path(argc>1?argv[1]:"build/material-fixtures");std::filesystem::create_directories(dir);
        testMaterialGrabRules();testState();testMultiplierView();testExport(dir);testUi();std::printf("Materials tests: %zu checks PASS\n",checks);return 0;
    }catch(std::exception const& error){std::fprintf(stderr,"Materials failure after %zu checks: %s\n",checks,error.what());return 1;}
}
