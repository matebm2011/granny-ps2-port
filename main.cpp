#include <tamtypes.h>
#include <kernel.h>
#include <sifrpc.h>
#include <loadfile.h>
#include <libpad.h>
#include <gsKit.h>
#include <dmaKit.h>
#include <math.h>

namespace GrannyPS2 {

constexpr int SCREEN_W = 640;
constexpr int SCREEN_H = 448;
constexpr int MAP_W = 10;
constexpr int MAP_H = 10;
constexpr float FOV = 1.0471975f; // ~60 grados

// 0 = piso libre, 1 = pared, 2 = puerta
constexpr int HOUSE_MAP[MAP_H][MAP_W] = {
    {1,1,1,1,1,1,1,1,1,1},
    {1,0,0,0,0,0,0,0,0,1},
    {1,0,1,1,0,0,0,0,0,1},
    {1,0,1,0,0,0,0,0,0,1},
    {1,0,0,0,0,0,1,0,0,1},
    {1,0,0,0,0,0,1,0,0,1},
    {1,0,0,0,0,0,0,0,0,1},
    {1,0,0,0,2,2,0,0,0,1},
    {1,0,0,0,0,0,0,0,0,1},
    {1,1,1,1,1,1,1,1,1,1}
};

struct Player {
    float x = 5.0f;
    float y = 5.0f;
    float angle = 0.0f;

    bool canWalk(float nx, float ny) const {
        int gx = static_cast<int>(nx);
        int gy = static_cast<int>(ny);
        if (gx < 0 || gx >= MAP_W || gy < 0 || gy >= MAP_H) return false;
        return HOUSE_MAP[gy][gx] == 0;
    }

    void moveForward(float step) {
        float dx = cosf(angle) * step;
        float dy = sinf(angle) * step;
        if (canWalk(x + dx * 2.0f, y)) x += dx;
        if (canWalk(x, y + dy * 2.0f)) y += dy;
    }

    void rotate(float deltaAngle) {
        angle += deltaAngle;
    }
};

class Game {
public:
    Game() {
        padBufAligned = padBuf;
    }

    void init() {
        initIop();
        padInit(0);
        padPortOpen(0, 0, padBufAligned);

        gsGlobal = gsKit_init_global();
        gsGlobal->PSM = GS_PSM_CT24;
        gsGlobal->PSMZ = GS_PSMZ_16S;
        gsGlobal->DoubleBuffering = GS_SETTING_ON;
        gsGlobal->ZBuffering = GS_SETTING_OFF;

        dmaKit_init(D_CTRL_RELE_OFF, D_CTRL_MFD_OFF, D_CTRL_STS_UNSPEC,
                    D_CTRL_STD_OFF, D_CTRL_RCYC_8, 1 << DMA_CHANNEL_GIF);
        dmaKit_chan_init(DMA_CHANNEL_GIF);

        gsKit_init_screen(gsGlobal);
        gsKit_mode_switch(gsGlobal, GS_ONESHOT);
    }

    void run() {
        u64 ceilCol  = GS_SETREG_RGBAQ(0x12, 0x10, 0x14, 0x80, 0x00);
        u64 floorCol = GS_SETREG_RGBAQ(0x28, 0x20, 0x18, 0x80, 0x00);

        while (true) {
            updateInput();
            renderScene(ceilCol, floorCol);
        }
    }

private:
    char padBuf[256] __attribute__((aligned(64)));
    char* padBufAligned = nullptr;
    padButtonStatus buttons{};
    GSGLOBAL* gsGlobal = nullptr;
    Player player{};

    static void initIop() {
        SifInitRpc(0);
        while (!SifIopReset("", 0)) {}
        while (!SifIopSync()) {}
        SifInitRpc(0);
        SifLoadFileInit();
        SifLoadModule("rom0:SIO2MAN", 0, nullptr);
        SifLoadModule("rom0:PADMAN", 0, nullptr);
    }

    void updateInput() {
        int state = padGetState(0, 0);
        if (state == PAD_STATE_STABLE || state == PAD_STATE_FINDCTP1) {
            if (padRead(0, 0, &buttons) != 0) {
                u32 paddata = 0xffff ^ buttons.btns;
                constexpr float rotSpeed = 0.045f;
                constexpr float moveSpeed = 0.07f;

                if ((paddata & PAD_L1) || buttons.rjoy_h < 90)  player.rotate(-rotSpeed);
                if ((paddata & PAD_R1) || buttons.rjoy_h > 165) player.rotate(rotSpeed);
                if ((paddata & PAD_UP) || buttons.ljoy_v < 90)  player.moveForward(moveSpeed);
                if ((paddata & PAD_DOWN) || buttons.ljoy_v > 165) player.moveForward(-moveSpeed);
            }
        }
    }

    void renderScene(u64 ceilCol, u64 floorCol) {
        gsKit_prim_sprite(gsGlobal, 0, 0, SCREEN_W, SCREEN_H / 2, 1, ceilCol);
        gsKit_prim_sprite(gsGlobal, 0, SCREEN_H / 2, SCREEN_W, SCREEN_H, 1, floorCol);

        constexpr int numRays = 160;
        constexpr float colW = static_cast<float>(SCREEN_W) / static_cast<float>(numRays);

        for (int r = 0; r < numRays; r++) {
            float rayAngle = (player.angle - FOV * 0.5f) +
                             (static_cast<float>(r) / static_cast<float>(numRays)) * FOV;
            float rx = cosf(rayAngle);
            float ry = sinf(rayAngle);

            float dist = 0.0f;
            int hit = 0;
            while (!hit && dist < 12.0f) {
                dist += 0.04f;
                int tx = static_cast<int>(player.x + rx * dist);
                int ty = static_cast<int>(player.y + ry * dist);
                if (tx < 0 || tx >= MAP_W || ty < 0 || ty >= MAP_H) {
                    hit = 1;
                } else if (HOUSE_MAP[ty][tx] > 0) {
                    hit = HOUSE_MAP[ty][tx];
                }
            }

            float perpDist = dist * cosf(rayAngle - player.angle);
            if (perpDist < 0.1f) perpDist = 0.1f;

            float wallH = static_cast<float>(SCREEN_H) / perpDist;
            if (wallH > SCREEN_H) wallH = SCREEN_H;

            float shade = 1.0f - (perpDist / 10.0f);
            if (shade < 0.12f) shade = 0.12f;

            u8 cr = (hit == 2) ? static_cast<u8>(130 * shade) : static_cast<u8>(95 * shade);
            u8 cg = (hit == 2) ? static_cast<u8>(65 * shade)  : static_cast<u8>(88 * shade);
            u8 cb = (hit == 2) ? static_cast<u8>(35 * shade)  : static_cast<u8>(78 * shade);

            float x0 = r * colW;
            float y0 = (SCREEN_H - wallH) * 0.5f;
            gsKit_prim_sprite(gsGlobal, x0, y0, x0 + colW + 1.0f, y0 + wallH, 2,
                              GS_SETREG_RGBAQ(cr, cg, cb, 0x80, 0x00));
        }

        gsKit_queue_exec(gsGlobal);
        gsKit_sync_flip(gsGlobal);
    }
};

} // namespace GrannyPS2

int main() {
    GrannyPS2::Game game;
    game.init();
    game.run();
    return 0;
}
