#include "libavz.h"
#include "avz_foley_1051.h"

// Script-level saves also reconcile zombie audio and the AvZ operation queue.
// 此函数是为了防止 LoadGame 过长的
void __ABeforeMakeNewBoard(std::vector<int>& zombieMusicRefCnts, std::vector<int>& zombieMusicIdxs) {
    for (auto idx : zombieMusicIdxs) {
        zombieMusicRefCnts.push_back(avz::en1051::LoopReferences(idx));
        if (zombieMusicRefCnts.back() != 0) {
            // 有音效要维持住
            AAsm::PlayFoleyPitch(idx);
        }
    }
    // aLogger->Info("{} {}", __LINE__, AMRef<int>(0x6a9ec0, 0x784, 0xa4 * AAsm::JACK_MUSIC_IDX + 0x4));

    // 舞王和小丑的音效
    auto&& mjMusicRefCnt = avz::en1051::LoopReferences(AAsm::MJ_MUSIC_IDX);
    if (mjMusicRefCnt != 0) {
        int mjCnt = 0;
        for (auto&& zombie : aAliveZombieFilter) {
            int type = zombie.Type();
            mjCnt += int(type == AWW_8 || type == ABW_9);
        }
        mjMusicRefCnt = mjCnt + 1;
    }
}

// 此函数是为了防止 LoadGame 过长的
void __AAfterLoadGame(std::vector<int>& zombieMusicRefCnts, std::vector<int>& zombieMusicIdxs) {
    // 如果没有舞王和舞伴就删除音效
    int mjCnt = 0;
    for (auto&& zombie : aAliveZombieFilter) {
        int type = zombie.Type();
        mjCnt += int(type == AWW_8 || type == ABW_9);

        if (zombie.FixationCountdown() == 0 && zombie.FreezeCountdown() == 0) {
            int type = zombie.Type();
            int state = zombie.State();
            // 处于活动状态，进行音乐播放
            if (type == AXC_15 && state == 15) {
                AAsm::PlayFoleyPitch(AAsm::JACK_MUSIC_IDX);
                avz::en1051::PlayingSong(zombie) = true;
            } else if (type == AKG_17 && state == 32) {
                AAsm::PlayFoleyPitch(AAsm::DIGGER_MUSIC_IDX);
                avz::en1051::PlayingSong(zombie) = true;
            }
        } else if (type == AXC_15) {
            // 冻结的僵尸没有持有音乐
            avz::en1051::PlayingSong(zombie) = false;
        }
    }
    if (mjCnt == 0) {
        int refCnt = avz::en1051::LoopReferences(AAsm::MJ_MUSIC_IDX);
        for (int i = 0; i < refCnt; ++i)
            AAsm::StopFoley(AAsm::MJ_MUSIC_IDX);
    }

    // 把之前增加的减回去
    for (int i = 0; i < zombieMusicIdxs.size(); ++i)
        if (zombieMusicRefCnts[i] != 0)
            AAsm::StopFoley(zombieMusicIdxs[i]);
}

void AAsm::LoadGame(const std::string& file) {
    // 此函数需要根据场景调用不同的函数
    // 如果没有切换场景，调用 LawnLoadGame 481FE0
    // 如果切换场景，调用 LoadGame 408DE0
    uint8_t pvzStr[28] = {0};
    void* tmpPtr = pvzStr;
    int scene = AGetMainObject()->Scene();
    MakePvzString(file.c_str(), &pvzStr);

    for (int i = 0; i < 2; ++i) {
        // 先增加音效的引用计数
        // 防止 MakeNewBoard 停止音乐
        // aLogger->Info("{} {}", __LINE__, AMRef<int>(0x6a9ec0, 0x784, 0xa4 * JACK_MUSIC_IDX + 0x4));
        std::vector<int> zombieMusicRefCnts;
        std::vector<int> zombieMusicIdxs = {AAsm::JACK_MUSIC_IDX, AAsm::DIGGER_MUSIC_IDX};
        __ABeforeMakeNewBoard(zombieMusicRefCnts, zombieMusicIdxs);
        MakeNewBoard();
        // aLogger->Info("{} {}", __LINE__, AMRef<int>(0x6a9ec0, 0x784, 0xa4 * JACK_MUSIC_IDX + 0x4));

        if (i == 0) // 首先尝试调用 LawnLoadGame
            asm volatile(
                // LawnLoadGame
                "pushl %[tmpPtr];"
                "movl 0x6a9ec0, %%ecx;"
                "movl 0x768(%%ecx), %%ecx;"
                "movl $0x481fe0, %%eax;"
                "call *%%eax;"
                "addl $0x4, %%esp;"
                :
                : [tmpPtr] "rm"(tmpPtr)
                : ASaveAllRegister);
        else // 场景切换需要调用 LoadGame
            asm volatile(
                // LoadGame
                "movl %[tmpPtr], %%eax;"
                "movl 0x6a9ec0, %%edi;"
                "movl 0x768(%%edi), %%edi;"
                "movl $0x408de0, %%ecx;"
                "call *%%ecx;"
                :
                : [tmpPtr] "rm"(tmpPtr)
                : ASaveAllRegister);
        // aLogger->Info("{} {}", __LINE__, AMRef<int>(0x6a9ec0, 0x784, 0xa4 * JACK_MUSIC_IDX + 0x4));
        __AAfterLoadGame(zombieMusicRefCnts, zombieMusicIdxs);
        // aLogger->Info("{} {}", __LINE__, AMRef<int>(0x6a9ec0, 0x784, 0xa4 * JACK_MUSIC_IDX + 0x4));

        // 这说明需要切换场景
        if (scene == AGetMainObject()->Scene())
            break;
    }

    asm volatile(
        // continue board
        "movl $0, %%eax;"
        "movl 0x6a9ec0, %%ecx;"
        "movl 0x768(%%ecx), %%ecx;"
        "movl $0x4127a0, %%edx;"
        "call *%%edx;"
        :
        : [tmpPtr] "rm"(tmpPtr)
        : ASaveAllRegister);
    // aLogger->Info("{} {}", __LINE__, AMRef<int>(0x6a9ec0, 0x784, 0xa4 * _JACK_MUSIC_IDX + 0x4));

    __aOpQueueManager.UpdateRefreshTime(true);

    FreePvzString(&pvzStr);
}

void AAsm::SaveGame(const std::string& file) {
    for (auto&& zombie : AObjSelector(&AZombie::Type, AJACK_IN_THE_BOX_ZOMBIE, &AZombie::State, 15))
        if (zombie.FixationCountdown() != 0 || zombie.FreezeCountdown() != 0)
            avz::en1051::PlayingSong(zombie) = zombie.MRef<bool>(0xba);
    SaveBoardFile(file);
}
