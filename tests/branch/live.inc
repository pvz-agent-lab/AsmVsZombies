// Optional interactive mode of the EN 1051 fixture. The private mailbox
// is single-producer/single-consumer. Publication uses an atomic rename.
// Only the game thread ever touches the board or a checkpoint.
struct LiveFight {
    int generation = 1, version = 0;
    int serial = 0, nextHandle = 1;
    std::map<int, std::unique_ptr<ALiveCheckpoint>> checkpoints;
    bool blocked = false;
    AMainObject* terminalBoard = nullptr;

    APlant* find(int r, int c, int type) {
        auto* b = AGetMainObject();
        for (int i=0;i<b->PlantCountMax();++i) {
            auto& p=b->PlantArray()[i];
            if (!p.IsDisappeared() && !p.IsCrushed() && p.Row()==r-1 &&
                p.Col()==c-1 && p.Type()==type)
                return &p;
        }
        return nullptr;
    }

    const char* action(int slot, int row, int col) {
        if (row<1 || row>6 || col<1 || col>9 || slot<0 || slot>10)
            return "invalid_action";
        auto* b=AGetMainObject();
        const int tick=b->GameClock();
        if (slot==0) {
            if (!find(row,col,30)) return "no_pumpkin";
            AAsm::ReleaseMouse();
            AAsm::ShovelPlant(col*80,AAsm::GridToOrdinate(row-1,col-1)+70);
            AAsm::ReleaseMouse();
            AFightFpFlags flags;
            require(AClearFightFpFlags(&flags),"fp_after_shovel");
            std::fprintf(fpLog,"shovel,%d,%u,%u\n",tick,unsigned(flags.x87),flags.mxcsr);
            if (find(row,col,30)) return "unconfirmed_action";
        } else {
            int k=slot-1;
            auto& card=b->SeedArray()[k];
            const bool imitator=deck[k]==63;
            const int type=imitator ? 14 : deck[k];
            if (imitator ? (card.Type()!=48 || card.ImitatorType()!=14) : card.Type()!=type)
                return "unsupported_card";
            if (!AAsm::IsSeedUsable(&card)) return "card_unavailable";
            if (AAsm::GetPlantRejectType(type,row-1,col-1)) return "invalid_target";
            int before=b->PlantNext();
            AAsm::ReleaseMouse();
            AAsm::PlantCard(col*80,AAsm::GridToOrdinate(row-1,col-1)+40,k);
            AAsm::ReleaseMouse();
            AFightFpFlags flags;
            require(AClearFightFpFlags(&flags),"fp_after_plant");
            std::fprintf(fpLog,"plant,%d,%u,%u\n",tick,unsigned(flags.x87),flags.mxcsr);
            // A white ice shroom is an imitator at commit. Its later change
            // into an ice shroom and detonation belong to subsequent updates.
            if (before==b->PlantNext() || !find(row,col,imitator ? 48 : type)) return "unconfirmed_action";
        }
        return b->GameClock()==tick ? "ok" : "unconfirmed_action";
    }

    // A response is a sequence of zero or more state rows and one receipt.
    void answer(const char* op, int g, int v, int tick, int x, int y, int z) {
        char finalName[96];
        std::snprintf(finalName,sizeof(finalName),"Z:/out/reply-%d",serial);
        FILE* f=trace("Z:/out/reply.tmp");
        const auto start=Clock::now();
        int steps=0, handle=0;
        size_t bytes=0;
        const char* code="ok";
        auto is=[op](const char* s){ return std::strcmp(op,s)==0; };
        auto* board=AGetMainObject();
        const bool recovering = is("restore") && terminalBoard && board==terminalBoard
            && AGetPvzBase()->GameUi()==AAsm::ZOMBIES_WON;
        if (!board || ((blocked || AGetPvzBase()->GameUi()!=3) && !recovering)) code="worker_blocked";
        else if (g!=generation) code="stale_generation";
        else if (v!=version || tick!=board->GameClock()) code="stale_observation";
        else if (is("advance")) {
            if (x<1 || x>5000) code="invalid_steps";
            while (steps<x && x<=5000) {
                AFightFpFlags flags {};
                int actual=AAdvanceFight(1,&flags);
                steps+=actual;
                version+=actual;
                std::fprintf(fpLog,"advance,%d,%u,%u\n",steps,unsigned(flags.x87),flags.mxcsr);
                if (actual==1 && AGetPvzBase()->GameUi()==AAsm::ZOMBIES_WON
                    && AGetMainObject()==board) {
                    record(f,steps,"game_lost");
                    code="game_lost";
                    terminalBoard=board;
                    blocked=true;
                    break;
                }
                if (actual!=1 || AGetPvzBase()->GameUi()!=3 || AGetMainObject()!=board) {
                    code="partial_advance";
                    blocked=true;
                    break;
                }
                record(f,steps,"advance");
            }
        } else if (is("plant") || is("shovel")) {
            code=(is("plant") && x==0) ? "invalid_action" : action(is("shovel") ? 0 : x,y,z);
            if (!std::strcmp(code,"ok")) ++version;
            if (!std::strcmp(code,"unconfirmed_action")) blocked=true;
        } else if (is("capture")) {
            if (checkpoints.size()>=16) code="checkpoint_limit";
            else {
                auto saved=std::make_unique<ALiveCheckpoint>();
                if (!saved->Capture()) {
                    code="capture_failed";
                    blocked=true;
                } else {
                    bytes=saved->BoardBytes();
                    handle=nextHandle++;
                    checkpoints.emplace(handle,std::move(saved));
                }
            }
        } else if (is("restore") || is("release")) {
            auto it=checkpoints.find(x);
            if (it==checkpoints.end()) code="checkpoint_missing";
            else if (is("release")) checkpoints.erase(it);
            else {
                ++generation;
                version=0;
                const bool restored=recovering ? it->second->RestoreAfterLoss(terminalBoard)
                                                : it->second->Restore();
                terminalBoard=nullptr;
                blocked=!restored;
                if (!restored) code="restore_failed";
            }
        } else if (!is("observe")) code="unknown_operation";

        if (!blocked && !steps) record(f,0,op);
        const auto elapsed=std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-start).count();
        std::fprintf(f,"{\"seq\":%d,\"code\":\"%s\",\"generation\":%d,\"version\":%d,"
            "\"executed_ticks\":%d,\"handle\":%d,\"bytes\":%zu,\"worker_us\":%lld,"
            "\"blocked\":%s,\"ui\":%d}\n",serial,code,generation,version,steps,handle,bytes,
            static_cast<long long>(elapsed),blocked?"true":"false",AGetPvzBase()->GameUi());
        require(!std::ferror(f) && !std::fclose(f),"mailbox_write");
        require(std::fflush(fpLog)==0,"fp_log");
        require(std::rename("Z:/out/reply.tmp",finalName)==0,"mailbox_publish");
    }
};

void live() {
    LiveFight fight;
    fight.answer("observe",1,0,AGetMainObject()->GameClock(),0,0,0);
    for (;;) {
        ++fight.serial;
        char file[96];
        std::snprintf(file,sizeof(file),"Z:/out/request-%d",fight.serial);
        FILE* in=nullptr;
        while (!(in=std::fopen(file,"rb"))) Sleep(5);
        char op[24] {};
        int serial,g,v,tick,x,y,z;
        int n=std::fscanf(in,"%d %23s %d %d %d %d %d %d",&serial,op,&g,&v,&tick,&x,&y,&z);
        std::fclose(in);
        require(n==8 && serial==fight.serial,"bad_request");
        if (!std::strcmp(op,"close")) break;
        fight.answer(op,g,v,tick,x,y,z);
    }
    std::fclose(fpLog);
    finish("completed");
}
