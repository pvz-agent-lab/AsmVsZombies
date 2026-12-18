// Isolated EN 1051 differential test. The launcher creates a new profile and
// calls this DLL via the existing AvZ test loader. No policy/runner is active.
#include "avz_asm.h"
#include "avz_branch.h"
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>

namespace {
using Clock = std::chrono::steady_clock;
unsigned seed;
int prefix, horizon;
char order[4];
bool scheduledBase;
FILE* logFile;
FILE* fpLog;
int previousUi = -1;
bool finished = false;

void finish(const char* status) {
    finished = true;
    std::fprintf(logFile, "result %s\n", status);
    std::fflush(logFile);
    if (auto* f = std::fopen("Z:/out/finished", "w")) {
        std::fprintf(f, "%s\n", status);
        std::fclose(f);
    }
}
void require(bool ok, const char* reason) {
    if (!ok) {
        finish(reason);
        ExitProcess(2);
    }
}

// One-time root recipe. Generate the wave list using the original engine.
constexpr int deck[] = {14, 63, 15, 2, 20, 30, 16, 8, 27, 17};
void setup(AMainObject* b) {
    constexpr int layout[][3] = {{2,1,41},{2,2,42},{5,1,41},{5,2,42},
        {3,1,41},{3,2,37},{3,3,41},{3,6,42},{4,1,41},{4,2,37},{4,3,41},{4,6,42}};
    b->CompletedRounds() = 1011;
    b->Sun() = 9990;
    b->MRef<unsigned>(0x561c) = seed;
    unsigned localSeed = seed;
    asm volatile("movl $0x75a910, %%eax; movl $0x5a9890, %%edx; call *%%edx"
        : "+c"(localSeed) : : "eax","edx","cc","memory");
    require(AWriteEngineCrtRand(seed) == seed, "crt_seed");
    auto* board = b;
    asm volatile("movl $0x40abb0, %%edx; call *%%edx"
        : "+a"(board) : : "edx","ecx","cc","memory");
    for (auto [r,c,k] : layout) {
        bool water = r == 3 || r == 4;
        if (water) AAsm::PutPlant(r-1,c-1,APlantType(16));
        AAsm::PutPlant(r-1,c-1,APlantType(k));
        if (!water || c == 6) AAsm::PutPlant(r-1,c-1,APlantType(30));
    }
    require(b->PlantCount() == 26 && b->Scene() == 3 && b->TotalWave() == 20, "invalid_setup");
}

// Save full MT words, not a cursor or a short board digest. Each line is one
// ordered boundary. Float coordinates use IEEE bits to avoid decimal rounding.
void record(FILE* f, int n, const char* event) {
    auto* b = AGetMainObject();
    const auto s = AFightSideState::Read();
    require(s.x87Control==0x027f && s.mxcsr==0x1f80,"fp_boundary");
    std::fprintf(f, R"({"n":%d,"event":"%s","ui":%d,"tick":%d,"wave":%d,"refresh":%d,"sun":%d,)",
        n,event,AGetPvzBase()->GameUi(),b->GameClock(),b->Wave(),b->RefreshCountdown(),b->Sun());
    std::fprintf(f, R"("mj":%d,"app":%d,"x87":%u,"mxcsr":%u,"crt":%u,"cursor":%u,"mt":")",
        s.mj,s.appUpdates,unsigned(s.x87Control),s.mxcsr,s.crt,s.mt.cursor);
    static constexpr char hex[] = "0123456789abcdef";
    char buf[8*AMTRand::WORD_COUNT];
    auto* next = buf;
    for (auto value : s.mt.words)
        for (int shift = 28; shift >= 0; shift -= 4) *next++ = hex[(value >> shift) & 15];
    std::fwrite(buf, 1, sizeof(buf), f);
    std::fputs(R"(","poolKeys":[)",f);
    for (unsigned i=0;i<s.poolKeys.size();i++)
        std::fprintf(f,"%s%u",i?",":"",s.poolKeys[i]);
    std::fputs(R"(],"cards":[)", f);
    for (int i=0; i<10; ++i) {
        auto& c = b->SeedArray()[i];
        std::fprintf(f,"%s[%d,%d,%d,%d,%d]",i?",":"",c.Type(),c.ImitatorType(),c.Cd(),c.InitialCd(),int(c.IsUsable()));
    }
    std::fputs(R"(],"plants":[)", f);
    bool comma = false;
    for (int i=0; i<b->PlantCountMax(); ++i) {
        auto& p = b->PlantArray()[i];
        if (p.IsDisappeared()) continue;
        std::fprintf(f,"%s[%u,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d]",comma?",":"",p.Id(),p.Row()+1,p.Col()+1,
            p.Type(),p.Hp(),p.State(),p.StateCountdown(),p.ShootCountdown(),p.ExplodeCountdown(),int(p.IsCrushed()),int(p.IsSleeping()));
        comma=true;
    }
    std::fputs(R"(],"zombies":[)", f);
    comma = false;
    for (int i=0; i<b->ZombieCountMax(); ++i) {
        auto& z=b->ZombieArray()[i];
        if (z.IsDisappeared()) continue;
        std::fprintf(f,"%s[%u,%d,%d,%u,%u,%u,%d,%d,%d,%d,%d,%d,%d,%d,%d]",comma?",":"",z.Id(),z.Row()+1,z.Type(),
            std::bit_cast<uint32_t>(z.Abscissa()),std::bit_cast<uint32_t>(z.Ordinate()),std::bit_cast<uint32_t>(z.Speed()),
            z.Hp(),z.OneHp(),z.TwoHp(),z.State(),z.StateCountdown(),z.FreezeCountdown(),z.SlowCountdown(),z.FixationCountdown(),int(z.IsEat()));
        comma=true;
    }
    std::fputs(R"(],"projectiles":[)",f);
    comma=false;
    for (int i=0; i<b->ProjectileCountMax(); ++i) {
        auto& p=b->ProjectileArray()[i];
        if (p.IsDisappeared()) continue;
        std::fprintf(f,"%s[%u,%d,%d]",comma?",":"",p.Id(),p.Type(),p.ExistTime());
        comma=true;
    }
    std::fputs(R"(],"items":[)",f);
    comma=false;
    for (int i=0; i<b->ItemCountMax(); ++i) {
        auto& item=b->ItemArray()[i];
        if (item.IsDisappeared()) continue;
        std::fprintf(f,"%s[%u,%d,%u,%u,%d]",comma?",":"",item.Id(),item.Type(),
            std::bit_cast<uint32_t>(item.Abscissa()),std::bit_cast<uint32_t>(item.Ordinate()),int(item.IsCollected()));
        comma=true;
    }
    std::fputs("]}\n",f);
}

void plant(int slot, int row, int col) {
    auto* b=AGetMainObject();
    auto* card=b->SeedArray()+slot;
    int reject=AAsm::GetPlantRejectType(deck[slot],row-1,col-1);
    if(card->Type()!=deck[slot] || !AAsm::IsSeedUsable(card) || reject) {
        std::fprintf(logFile,"rejected tick=%d slot=%d row=%d col=%d reason=%d\n",b->GameClock(),slot,row,col,reject);
        require(false,"action_precondition");
    }
    int before=b->PlantCount();
    AAsm::ReleaseMouse();
    AAsm::PlantCard(col*80,AAsm::GridToOrdinate(row-1,col-1)+40,slot);
    AAsm::ReleaseMouse();
    AFightFpFlags flags;
    require(AClearFightFpFlags(&flags),"fp_after_commit");
    std::fprintf(fpLog,"plant,%d,%u,%u\n",b->GameClock(),unsigned(flags.x87),flags.mxcsr);
    require(b->PlantCount()==before+1,"plant_rejected");
}

void runUpdates(FILE* f,int count, bool useBase=false) {
    for(int i=1;i<=count;i++) {
        AFightFpFlags flags {};
        int advanced=AAdvanceFight(1,&flags);
        std::fprintf(fpLog,"advance,%d,%u,%u\n",i,unsigned(flags.x87),flags.mxcsr);
        if(advanced!=1 || AGetPvzBase()->GameUi()!=AAsm::PLAYING) {
            std::fprintf(logFile,"stopped requested=%d completed=%d ui=%d\n",count,i-1+advanced,AGetPvzBase()->GameUi());
            std::fclose(f);
            require(false,"unexpected_end");
        }
        record(f,i,"advance");
        if (useBase && scheduledBase && i==200) {
            plant(0,1,4);
            record(f,i,"ice_1_4");
        }
        if (useBase && scheduledBase && i==700) {
            plant(2,5,5);
            record(f,i,"doom_5_5");
        }
    }
    require(!std::ferror(f) && std::fclose(f)==0,"trace_io");
}

FILE* trace(const char* path) {
    auto* f=std::fopen(path,"wb");
    require(f!=nullptr,"open_trace");
    return f;
}
#include "live.inc"

void experiment() {
    auto* app=AGetPvzBase();
    auto* b=AGetMainObject();
    for (int i=0;i<10;i++) {
        auto& card=b->SeedArray()[i];
        require((card.Type()==48 ? 49+card.ImitatorType() : card.Type())==deck[i],"deck");
    }
    // Explicit root anchors only. Never reseed a branch.
    auto initial=AFightSideState::Read();
    initial.mj=10000;
    initial.appUpdates=10000;
    initial.x87Control=0x027f;
    initial.mxcsr=0x1f80;
    require(initial.Restore(),"clock_fp_anchor");
    require(AClearFightFpFlags(),"fp_anchor");
    fpLog=trace("Z:/out/raw-fp.csv");
    std::fputs("event,index,x87_flags,mxcsr_flags\nprefix,0,0,0\n",fpLog);
    auto* list=trace("Z:/out/waves.bin");
    require(std::fwrite(b->ZombieList(),sizeof(uint32_t),1000,list)==1000 && !std::fclose(list),"wave_io");
    if (!std::strcmp(order,"RPC")) {
        live();
        return;
    }
    auto* start=trace("Z:/out/prefix.jsonl");
    record(start,0,"root");
    runUpdates(start,prefix);
    require(app->GameUi()==3 && b->Wave()>=1 && b->ZombieCount()>0,"empty_parent");
    ALiveCheckpoint parent;
    require(!parent.Restore() && AAdvanceFight(0)==0 && AAdvanceFight(-1)==0,"empty_restore");
    auto begin=Clock::now();
    require(parent.Capture(),"capture");
    auto micros=[](Clock::time_point t){return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-t).count();};
    auto elapsed=micros(begin);
    std::fprintf(logFile,"capture %zu %lld\n",parent.BoardBytes(),static_cast<long long>(elapsed));
    require(!parent.Capture(),"overwrite_guard");
    for(int pass=0;pass<3;pass++) {
        std::fprintf(fpLog,"pass,%d,0,0\n",pass);
        if(pass>0) {
            auto t=Clock::now();
            require(parent.Restore(),"restore");
            std::fprintf(logFile,"restore %d %lld\n",pass,static_cast<long long>(micros(t)));
        }
        char path[64];
        std::snprintf(path,sizeof(path),"Z:/out/%d-%c.jsonl",pass,order[pass]);
        auto* f=trace(path);
        record(f,0,"parent");
        if(order[pass]=='B') {
            plant(7,5,7);
            record(f,0,"puff_5_7");
        }
        runUpdates(f,horizon,true);
        std::fprintf(logFile,"branch %c %d %d\n",order[pass],pass,horizon);
        std::fflush(logFile);
    }
    require(!std::ferror(fpLog) && !std::fclose(fpLog),"fp_log");
    finish("completed");
}

void update() {
    static int selecting=-1;
    static bool entered=false;
    auto* app=AGetPvzBase();
    int ui=app->GameUi();
    if(ui!=previousUi){
        std::fprintf(logFile,"UI %d\n",ui);
        std::fflush(logFile);
        previousUi=ui;
    }
    if(!entered && ui==1 && app->MPtr(0x82c)){
        entered=true;
        app->TickMs()=1;
        AAsm::EnterGame(14);
        return;
    }
    auto* b=AGetMainObject();
    if(entered && b && ui==2) {
        if(selecting<0){setup(b);selecting=0;}
        if(b->Words()->DisappearCountdown() || b->SelectCardUi_m()->OrizontalScreenOffset()!=4250)return;
        if(selecting<10) {
            int k=deck[selecting++];
            if(k>=49)AAsm::ChooseImitatorCard(k-49);
            else AAsm::ChooseCard(k);
        } else if(selecting==10){AAsm::PickRandomSeeds();selecting++;}
    }
    if(entered && ui==3 && b)experiment();
}
}

extern "C" void __cdecl branchStep() {
    if(!logFile) {
        logFile=std::fopen("Z:/out/probe.log","w");
        if(!logFile)ExitProcess(3);
        std::setvbuf(logFile,nullptr,_IONBF,0);
        auto* f=std::fopen("config.txt","r");
        int schedule=-1;
        require(f && std::fscanf(f,"%u%d%d%d%3s",&seed,&prefix,&horizon,&schedule,order)==5,"config");
        require((schedule==0 || schedule==1) && (!std::strcmp(order,"ABA") || !std::strcmp(order,"BAB")
            || (schedule==0 && !std::strcmp(order,"RPC"))),"config_values");
        scheduledBase=schedule;
        std::fclose(f);
        require(AIsRngLayoutValid(),"rng_layout");
        std::fprintf(logFile,"layout ok %u %d %d %s\n",seed,prefix,horizon,order);
        std::fprintf(logFile,"base %s\n",scheduledBase?"ice-doom-v2":"empty-v1");
    }
    if(finished){Sleep(25);return;}
    update();
    if(!finished) AAsm::GameTotalLoop();
}

// Use the same game-thread entry as the existing LiangYiVerified test fixture.
BOOL APIENTRY DllMain(HINSTANCE,DWORD reason,LPVOID) {
    if(reason==DLL_PROCESS_ATTACH){
        auto* slot=reinterpret_cast<uintptr_t*>(0x667bc0);
        DWORD old;
        if(*slot!=0x452650 || !VirtualProtect(slot,sizeof(*slot),PAGE_READWRITE,&old))return FALSE;
        *slot=reinterpret_cast<uintptr_t>(&branchStep);
        VirtualProtect(slot,sizeof(*slot),old,&old);
    }
    return TRUE;
}
