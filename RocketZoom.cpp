// RocketZoom.asi v3.2 - GTA III 1.0 / GTA Vice City 1.0 / GTA San Andreas 1.0 US (um unico .asi)
//
// Ao mirar com o lanca-foguetes da para dar zoom in / zoom out, usando os MESMOS valores da sniper
// de cada jogo (limites de FOV, velocidade do zoom e reducao da sensibilidade com o zoom):
//
//   GTA III  : valores da sniper do III  (FOV 70 -> 15, velocidade (255*dt+10000)*0.0001, sens = FOV*0.0125)
//   Vice City: valores da sniper do VC   (idem, lidos do proprio exe do VC)
//   GTA SA   : valores da sniper do SA   (limite 15, igual a v2)
//
// O GTA III nao tem camera fotografica. No Vice City o modo 46 (camera da missao de fotos, FOV minimo 3)
// NAO e usado: o minimo vem da sniper (modo 7).
//
// ================= COMO FUNCIONA (III e VC) =================
//  - Modo de camera 7 = sniper, modo 8 = lanca-foguetes (mesmos numeros nos dois jogos).
//  - A rotina da camera do lanca-foguetes (III 0x461AF0, VC 0x47A20E) faz todo frame
//        mov [cam+FOV], 70.0f      (III: FOV em +0xB0 | VC: FOV em +0xB4)
//    e depois usa esse FOV como multiplicador da velocidade da mira (FOV * 0.0125 * entrada), igual a
//    rotina da sniper. O plugin troca esse "mov" de 10 bytes por um "call" para uma funcao propria que grava o
//    FOV com zoom. Como o jogo ja usa o campo FOV da camera para a sensibilidade, a mira fica mais lenta com zoom
//    IGUAL a sniper, sem alterar mais nada.
//  - Entrada: o plugin chama as MESMAS funcoes de CPad que a sniper usa para zoom in / zoom out
//    (III: 0x493E00 in / 0x493E70 out | VC: 0x4A9E90 in / 0x4A9E20 out | GetPad: III 0x492F60, VC 0x4AB060),
//    entao os botoes/roda configurados para o zoom da sniper tambem valem para o lanca-foguetes.
//  - Roda do mouse (igual a sniper): cada giro move o alvo do zoom +-10 graus e o FOV caminha ate ele com a
//    funcao de suavizacao do proprio jogo (III 0x456F40 / VC 0x4864E3, fator 0.5 / 0.25). So vale se o zoom da
//    sniper estiver associado a roda nos controles, igual ao jogo (checado via GetControllerKeyAssociatedWithAction).
//  - Page Up / Page Down e botoes (segurados): continuo, a cada frame FOV *= f ou /= f, f = ...
//  - Velocidade: a cada frame FOV *= f (zoom out) ou FOV /= f (zoom in), f = (255*timestep + 10000) * 0.0001
//    (constantes lidas do exe de cada jogo; timestep = CTimer::ms_fTimeStep).
//  - Limites: minimo e maximo lidos do exe (15.0 e 70.0), a menos que o .ini peca outro valor.
//  - Nada e gravado se os bytes do jogo nao forem os esperados (checagem de assinatura).
//
// ================= GTA SA (igual a v2) =================
//  Modos de camera 8 (RPG) e 51 (Heat-Seeker); hook em CDraw::SetFOV (call em 0x52C976) multiplica o FOV por
//  zoom/70; sensibilidade: os dois "fld [esi+0xB4]" de CCam::Process_Rocket (0x511D3E / 0x511DEC) leem uma
//  variavel do plugin. Roda do mouse (CPad mouse Z 0xB73420) e RT/LT (CPad 0xB73458, +0x0E/+0x0A).
//
// ================= ANALOGICO ESQUERDO (StickZoom=1 no .ini) =================
//  O zoom passa a ser feito pelo analogico esquerdo do controle: PARA CIMA aproxima, PARA BAIXO afasta, com velocidade
//  proporcional a inclinacao (apos a zona morta StickDeadzone). Le LeftStickY do CPad (+0x02, short: -128 cima .. +127 baixo).
//    SA     : substitui o LT/RT (PadButtons e ignorado enquanto StickZoom=1).
//    III/VC : o jogo nao separa teclado/roda/botoes (a mesma funcao do jogo responde a todos), entao o analogico e
//             somado ao que ja funcionava; para usar so o analogico no controle, desassocie os botoes de zoom da sniper
//             nos controles do jogo.
//
// NADA DISSO FOI COMPILADO NEM TESTADO DENTRO DO JOGO.
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>

enum Game { G_NONE = 0, G_III, G_VC, G_SA };

static HMODULE hSelf = NULL;
static char    gIni[MAX_PATH];
static bool    gLog = false;
static Game    gGame = G_NONE;

// ---- opcoes do .ini ----
static float gMinFovCfg = 0.0f;    // 0 = usa o minimo da sniper do jogo
static float gMaxFovCfg = 0.0f;    // 0 = usa o maximo da sniper do jogo
static float gSpeed     = 1.0f;
static bool  gWheel     = true;    // so SA
static bool  gPadKeys   = true;    // so SA
static bool  gHeatSeek  = true;    // so SA
static bool  gScaleSens = true;
static bool  gStickZoom = false;   // analogico esquerdo: cima aproxima, baixo afasta
static int   gStickDead = 30;      // zona morta do analogico (0..120)

static float gMinFov = 15.0f;
static float gMaxFov = 70.0f;
static float gTarget = 70.0f;
static float gCur    = 70.0f;
static int   gLogCount = 0;
static volatile float gAimFov = 70.0f;   // variavel lida pelos "fld" de sensibilidade quando patchados

static void Log(const char* fmt, ...)
{
    if (!gLog) return;
    char path[MAX_PATH];
    if (!GetModuleFileNameA(hSelf, path, MAX_PATH)) return;
    char* dot = strrchr(path, '.');
    if (dot) strcpy(dot, ".log"); else strcat(path, ".log");
    FILE* f = fopen(path, "a");
    if (!f) return;
    fprintf(f, "[%lu] ", GetTickCount());
    va_list ap; va_start(ap, fmt); vfprintf(f, fmt, ap); va_end(ap);
    fprintf(f, "\n");
    fclose(f);
}

// ---------- leitura segura (os enderecos de um jogo nao existem no exe dos outros) ----------
static bool Readable(uintptr_t a, size_t n)
{
    MEMORY_BASIC_INFORMATION mbi;
    uintptr_t end = a + n;
    while (a < end)
    {
        if (!VirtualQuery((void*)a, &mbi, sizeof mbi)) return false;
        if (mbi.State != MEM_COMMIT) return false;
        if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
        a = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
    }
    return true;
}
static bool BytesAre(uintptr_t a, const uint8_t* b, size_t n)
{
    return Readable(a, n) && memcmp((const void*)a, b, n) == 0;
}
static float ReadF(uintptr_t a) { return *(volatile float*)a; }

// Analogico esquerdo -> intensidade do zoom: > 0 = aproximar (analogico para cima), < 0 = afastar, 0 = zona morta.
// 'padBase' = inicio do CPad (NewState em +0; LeftStickY em +0x02: negativo = cima).
static float StickZoomAxis(uintptr_t padBase)
{
    if (!gStickZoom || !padBase || !Readable(padBase + 2, 2)) return 0.0f;
    int ly = *(volatile int16_t*)(padBase + 2);
    int mag = ly < 0 ? -ly : ly;
    if (mag > 127) mag = 127;
    if (mag <= gStickDead) return 0.0f;
    float k = (float)(mag - gStickDead) / (float)(127 - gStickDead);   // 0..1 depois da zona morta
    return ly < 0 ? k : -k;
}

static bool WriteBytes(uintptr_t at, const uint8_t* b, size_t n)
{
    DWORD old;
    if (!VirtualProtect((void*)at, n, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy((void*)at, b, n);
    VirtualProtect((void*)at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)at, n);
    return true;
}

static float ReadIniFloat(const char* key, float def)
{
    char buf[32], d[32];
    sprintf(d, "%g", def);
    GetPrivateProfileStringA("RocketZoom", key, d, buf, sizeof buf, gIni);
    return (float)atof(buf);
}

static void ClampLimits(float defMin, float defMax)
{
    gMinFov = gMinFovCfg > 0.0f ? gMinFovCfg : defMin;
    gMaxFov = gMaxFovCfg > 0.0f ? gMaxFovCfg : defMax;
    if (gMinFov < 1.0f) gMinFov = 1.0f;
    if (gMaxFov > 70.0f) gMaxFov = 70.0f;
    if (gMinFov > gMaxFov) gMinFov = gMaxFov;
    gTarget = gCur = gMaxFov;
}

// patch "fld DWORD PTR [reg+FOV]" (6 bytes) -> "fld DWORD PTR ds:[&gAimFov]" (6 bytes)
static bool PatchSensToVar(uintptr_t at)
{
    uint8_t b[6];
    b[0] = 0xD9; b[1] = 0x05;
    *(uint32_t*)(b + 2) = (uint32_t)(uintptr_t)&gAimFov;
    return WriteBytes(at, b, 6);
}

// =====================================================================================================
//                                      GTA III  /  VICE CITY
// =====================================================================================================
struct OldGameInfo
{
    const char* name;
    uintptr_t siteForce70;            // mov [cam+FOV], 70.0f  (10 bytes) na rotina do lanca-foguetes
    uint8_t   forceBytes[10];
    uintptr_t siteSens1, siteSens2;   // fld [cam+FOV] (6 bytes): sensibilidade da mira do lanca-foguetes
    uint8_t   sensBytes[6];
    uintptr_t fnGetPad;               // CPad* __cdecl GetPad(int)
    uintptr_t fnZoomIn, fnZoomOut;    // bool CPad::xxx()  (thiscall) - as mesmas que a sniper usa
    uint8_t   padSig[5];              // inicio das funcoes de zoom (assinatura)
    uintptr_t timeStep;               // CTimer::ms_fTimeStep
    uintptr_t c255, c10000, c1e4;     // constantes da formula de velocidade do zoom da sniper
    uintptr_t minFov, maxFov;         // limites da sniper (15.0 e 70.0)
    uint32_t  fovOffset;              // offset de FOV em CCam
    // --- passo de zoom da roda do mouse (igual a sniper) ---
    uintptr_t ctrlMgr;                // ControlsManager (this de GetControllerKeyAssociatedWithAction)
    uintptr_t fnKeyAssoc;             // int __thiscall GetControllerKeyAssociatedWithAction(int action)  (ret 4)
    uintptr_t wheelFlagA, wheelFlagB; // bytes do CPad: mouse wheel (cima / baixo) neste frame
    uintptr_t fnSmooth;               // void __cdecl Smooth(float target, float* cur, float* vel, float, float, int)
    uintptr_t cStep, cHalf, cQuarter; // 10.0 (passo), 0.5 (limiar), 0.25 (suavizacao)
};

static const OldGameInfo INFO_III = {
    "GTA III 1.0",
    0x461B25, { 0xC7, 0x85, 0xB0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x8C, 0x42 },
    0x461D11, 0x461D9E, { 0xD9, 0x85, 0xB0, 0x00, 0x00, 0x00 },
    0x492F60, 0x493E00, 0x493E70, { 0x89, 0xCA, 0x80, 0xBA, 0xDF },
    0x8E2CB4,
    0x5F0670, 0x5F0674, 0x5F0678,
    0x5F0480, 0x5F067C,
    0xB0,
    0x8F43A4, 0x58F740, 0x8809F3, 0x8809F4,
    0x456F40,
    0x5F0428, 0x5F0464, 0x5F049C
};
static const OldGameInfo INFO_VC = {
    "Vice City 1.0",
    0x47A24D, { 0xC7, 0x85, 0xB4, 0x00, 0x00, 0x00, 0x00, 0x00, 0x8C, 0x42 },
    0x47A470, 0x47A4F7, { 0xD9, 0x85, 0xB4, 0x00, 0x00, 0x00 },
    0x4AB060, 0x4A9E90, 0x4A9E20, { 0x89, 0xCA, 0x66, 0x83, 0xBA },
    0x975424,
    0x68AE8C, 0x68ADC4, 0x68B014,
    0x68AE28, 0x68AEC0,
    0xB4,
    0x9B491C, 0x615F60, 0x94D78B, 0x94D78C,
    0x4864E3,
    0x68AF74, 0x68AE08, 0x68AF24
};
static const OldGameInfo* gOld = NULL;

typedef void* (__cdecl *GetPad_t)(int);
typedef bool  (__thiscall *PadFn_t)(void*);
typedef int   (__thiscall *KeyAssoc_t)(void*, int);
typedef void  (__cdecl *Smooth_t)(float, float*, float*, float, float, int);

static LARGE_INTEGER gQpcFreq;
static double        gLastMs = -1e9;
static float         gVel = 0.0f;       // "velocidade" do FOV usada pela suavizacao do jogo (campo +0xB4/+0xB8 da CCam na sniper)

static double NowMs()
{
    LARGE_INTEGER c; QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1000.0 / (double)gQpcFreq.QuadPart;
}

// Reproduz o bloco de zoom da rotina da sniper (III 0x462420 / VC 0x479410):
//  1) roda do mouse (se o zoom estiver associado a roda e houver giro neste frame): passo de +-10 graus
//     (alvo = FOV -/+ 10) e o FOV caminha ate o alvo com a funcao de suavizacao do proprio jogo;
//  2) PageUp/PageDown / botoes (segurados): FOV *= f ou /= f a cada frame; o alvo vira o FOV atual.
static void OldZoomStep(const OldGameInfo* g)
{
    void* pad = ((GetPad_t)g->fnGetPad)(0);
    bool step = false;

    int k7 = ((KeyAssoc_t)g->fnKeyAssoc)((void*)g->ctrlMgr, 7);
    int k8 = ((KeyAssoc_t)g->fnKeyAssoc)((void*)g->ctrlMgr, 8);
    bool wheelBound = (k7 != 0) && ((k7 == 4 || k7 == 5) || k8 == 4 || k8 == 5);
    if (wheelBound && (*(volatile uint8_t*)g->wheelFlagA || *(volatile uint8_t*)g->wheelFlagB))
    {
        if (((PadFn_t)g->fnZoomIn)(pad))       { gTarget = gCur - ReadF(g->cStep); step = true; }
        else if (((PadFn_t)g->fnZoomOut)(pad)) { gTarget = gCur + ReadF(g->cStep); step = true; }
    }

    bool zout = ((PadFn_t)g->fnZoomOut)(pad);
    bool zin  = zout ? false : ((PadFn_t)g->fnZoomIn)(pad);
    const float stick = StickZoomAxis((uintptr_t)pad);
    if (stick != 0.0f && !step)
    {
        // analogico esquerdo: mesma formula do zoom continuo, com a intensidade proporcional a inclinacao
        const float ts = ReadF(g->timeStep);
        float f = (ReadF(g->c255) * ts + ReadF(g->c10000)) * ReadF(g->c1e4);
        f = 1.0f + (f - 1.0f) * gSpeed * (stick > 0.0f ? stick : -stick);
        if (stick > 0.0f) gCur /= f; else gCur *= f;       // cima = aproxima
        gVel = 0.0f;
        gTarget = gCur;
    }
    else if ((zout || zin) && !step)
    {
        const float ts = ReadF(g->timeStep);
        float f = (ReadF(g->c255) * ts + ReadF(g->c10000)) * ReadF(g->c1e4);   // formula da sniper
        f = 1.0f + (f - 1.0f) * gSpeed;
        if (zout) gCur *= f; else gCur /= f;
        gVel = 0.0f;
        gTarget = gCur;
    }
    else
    {
        float d = gTarget - gCur;
        if (d < 0.0f) d = -d;
        if (d > ReadF(g->cHalf))
            ((Smooth_t)g->fnSmooth)(gTarget, &gCur, &gVel, ReadF(g->cHalf), ReadF(g->cQuarter), 0);
        else
            gVel = 0.0f;
    }
    if (gCur > gMaxFov) gCur = gMaxFov;
    if (gCur < gMinFov) gCur = gMinFov;
}

// Chamada pelo jogo no lugar de "mov [cam+FOV], 70.0f" da rotina do lanca-foguetes (so roda mirando com o RPG)
static void __cdecl OldRocketHook(void* cam)
{
    const OldGameInfo* g = gOld;
    double now = NowMs();
    double dt  = now - gLastMs;
    if (dt > 250.0)                     // ficou um tempo sem mirar (ou jogo pausado): cada mira comeca sem zoom
    { gTarget = gCur = gMaxFov; gVel = 0.0f; }
    if (dt > 2.0 || dt < 0.0)           // so atualiza uma vez por frame
    {
        gLastMs = now;
        OldZoomStep(g);
        if (gLogCount < 6 && fabsf(gCur - gMaxFov) > 0.5f)
        { ++gLogCount; Log("Zoom no lanca-foguetes: FOV %.2f alvo %.2f (min %.1f max %.1f)", gCur, gTarget, gMinFov, gMaxFov); }
    }
    *(float*)((uint8_t*)cam + g->fovOffset) = gCur;
}

__declspec(naked) static void OldRocketStub()
{
    __asm {
        pushfd
        push eax
        push ecx
        push edx
        push ebp            // ebp = CCam* (a rotina do jogo usa ebp como "this")
        call OldRocketHook
        add  esp, 4
        pop  edx
        pop  ecx
        pop  eax
        popfd
        ret
    }
}

static bool MatchOld(const OldGameInfo& g)
{
    if (!BytesAre(g.siteForce70, g.forceBytes, sizeof g.forceBytes)) return false;
    if (!BytesAre(g.siteSens1, g.sensBytes, sizeof g.sensBytes)) return false;
    if (!BytesAre(g.siteSens2, g.sensBytes, sizeof g.sensBytes)) return false;
    if (!BytesAre(g.fnZoomIn,  g.padSig, sizeof g.padSig)) return false;
    if (!BytesAre(g.fnZoomOut, g.padSig, sizeof g.padSig)) return false;
    if (!Readable(g.fnGetPad, 1) || !Readable(g.timeStep, 4) || !Readable(g.c255, 4) || !Readable(g.c10000, 4)
        || !Readable(g.c1e4, 4) || !Readable(g.minFov, 4) || !Readable(g.maxFov, 4)) return false;
    if (fabsf(ReadF(g.c255) - 255.0f) > 1e-3f) return false;
    if (fabsf(ReadF(g.c10000) - 10000.0f) > 1e-1f) return false;
    if (fabsf(ReadF(g.c1e4) - 0.0001f) > 1e-7f) return false;
    if (fabsf(ReadF(g.maxFov) - 70.0f) > 1e-3f) return false;
    if (fabsf(ReadF(g.minFov) - 15.0f) > 1e-3f) return false;
    static const uint8_t keySig[7]    = { 0x8B, 0x44, 0x24, 0x04, 0xC1, 0xE0, 0x05 };
    static const uint8_t smoothSig[7] = { 0x83, 0xEC, 0x08, 0x8B, 0x54, 0x24, 0x10 };
    if (!BytesAre(g.fnKeyAssoc, keySig, sizeof keySig)) return false;
    if (!BytesAre(g.fnSmooth, smoothSig, sizeof smoothSig)) return false;
    if (!Readable(g.wheelFlagA, 1) || !Readable(g.wheelFlagB, 1) || !Readable(g.ctrlMgr, 4)) return false;
    if (!Readable(g.cStep, 4) || !Readable(g.cHalf, 4) || !Readable(g.cQuarter, 4)) return false;
    if (fabsf(ReadF(g.cStep) - 10.0f) > 1e-3f) return false;
    if (fabsf(ReadF(g.cHalf) - 0.5f) > 1e-3f) return false;
    if (fabsf(ReadF(g.cQuarter) - 0.25f) > 1e-3f) return false;
    return true;
}

static bool InstallOld(const OldGameInfo& g)
{
    gOld = &g;
    QueryPerformanceFrequency(&gQpcFreq);
    ClampLimits(ReadF(g.minFov), ReadF(g.maxFov));      // min/max da sniper do jogo

    uint8_t patch[10];
    patch[0] = 0xE8;
    *(int32_t*)(patch + 1) = (int32_t)((uintptr_t)&OldRocketStub - (g.siteForce70 + 5));
    memset(patch + 5, 0x90, 5);
    bool ok = WriteBytes(g.siteForce70, patch, sizeof patch);

    // ScaleSensitivity = 0: a mira nao fica mais lenta com zoom (le um FOV fixo de 70 na conta da sensibilidade)
    if (ok && !gScaleSens)
    {
        gAimFov = 70.0f;
        bool a = PatchSensToVar(g.siteSens1), b = PatchSensToVar(g.siteSens2);
        if (!a || !b) Log("Sensibilidade fixa: falha ao gravar (%d,%d)", (int)a, (int)b);
    }
    return ok;
}

// =====================================================================================================
//                                              GTA SA 1.0 US  (igual a v2)
// =====================================================================================================
static const uintptr_t SA_VERSION_ADDR = 0x82457C;
static const uint32_t  SA_VERSION_OK   = 0x94BF;
static const uintptr_t SA_SITE_SETFOV  = 0x52C976;
static const uintptr_t SA_FN_SETFOV    = 0x6FF410;
static const uintptr_t SA_THE_CAMERA   = 0xB6F028;
static const uintptr_t SA_PAD0         = 0xB73458;
static const uintptr_t SA_MOUSE_Z      = 0xB73420;
static const uintptr_t SA_TIMESTEP     = 0xB7CB5C;
static const uintptr_t SA_FRAME_COUNT  = 0xB7CB4C;
static const uintptr_t SA_SITE_SENS_PAD   = 0x511D3E;
static const uintptr_t SA_SITE_SENS_MOUSE = 0x511DEC;
static const uint8_t   SA_SENS_ORIG[6]    = { 0xD9, 0x86, 0xB4, 0x00, 0x00, 0x00 };
static const int SA_MODE_ROCKET    = 8;
static const int SA_MODE_ROCKET_HS = 51;

typedef void (__cdecl *SetFOV_t)(float fov);
static unsigned gLastFrame = 0xFFFFFFFFu;

static int SA_ActiveCamMode()
{
    uint8_t active = *(volatile uint8_t*)(SA_THE_CAMERA + 0x59);
    if (active > 2) return -1;
    return *(volatile uint16_t*)(SA_THE_CAMERA + 0x180 + (uintptr_t)active * 0x238);
}
static bool SA_AimingRocket(int mode)
{
    return mode == SA_MODE_ROCKET || (gHeatSeek && mode == SA_MODE_ROCKET_HS);
}
static inline float ClampFov(float v) { return v < gMinFov ? gMinFov : (v > gMaxFov ? gMaxFov : v); }

static void SA_UpdateZoom()
{
    const float ts = *(volatile float*)SA_TIMESTEP;
    float tgt = gTarget;
    if (gWheel)
    {
        float z = *(volatile float*)SA_MOUSE_Z;
        if (z != 0.0f)
        {
            float f = (fabsf(z) * 7.0f + 10000.0f) * 0.0001f;
            f = 1.0f + (f - 1.0f) * gSpeed;
            tgt = (z > 0.0f) ? tgt / f : tgt * f;
        }
    }
    if (gStickZoom)
    {
        // analogico esquerdo: cima aproxima, baixo afasta (substitui o LT/RT)
        const float stick = StickZoomAxis(SA_PAD0);
        if (stick != 0.0f)
        {
            float f = (ts * 255.0f + 10000.0f) * 0.0001f;
            f = 1.0f + (f - 1.0f) * gSpeed * (stick > 0.0f ? stick : -stick);
            if (stick > 0.0f) tgt /= f; else tgt *= f;
        }
    }
    else if (gPadKeys)
    {
        volatile short* pad = (volatile short*)SA_PAD0;
        bool zin  = pad[0x0E / 2] > 30;
        bool zout = pad[0x0A / 2] > 30;
        float f = (ts * 255.0f + 10000.0f) * 0.0001f;
        f = 1.0f + (f - 1.0f) * gSpeed;
        if (zin && !zout)      tgt /= f;
        else if (zout && !zin) tgt *= f;
    }
    gTarget = ClampFov(tgt);
    gCur += (gTarget - gCur) * 0.35f;
    if (fabsf(gTarget - gCur) < 0.01f) gCur = gTarget;
}

static void __cdecl SA_HookSetFOV(float fov)
{
    int mode = SA_ActiveCamMode();
    if (SA_AimingRocket(mode))
    {
        unsigned frame = *(volatile unsigned*)SA_FRAME_COUNT;
        if (frame != gLastFrame) { gLastFrame = frame; SA_UpdateZoom(); }
        float out = fov * (gCur / 70.0f);
        if (gLogCount < 6 && fabsf(gCur - 70.0f) > 0.5f)
        { ++gLogCount; Log("Zoom no lanca-foguetes: modo=%d, FOV %.1f -> %.1f", mode, fov, out); }
        fov = out;
        gAimFov = gScaleSens ? gCur : 70.0f;
    }
    else
    {
        gTarget = gCur = gMaxFov;
        gLastFrame = 0xFFFFFFFFu;
        gAimFov = 70.0f;
    }
    ((SetFOV_t)SA_FN_SETFOV)(fov);
}

static uintptr_t CallTarget(uintptr_t site)
{
    uint8_t* c = (uint8_t*)site;
    if (c[0] != 0xE8) return 0;
    return site + 5 + (uintptr_t)(intptr_t)(*(int32_t*)(c + 1));
}
static bool WriteCall(uintptr_t at, void* target)
{
    uint8_t b[5];
    b[0] = 0xE8;
    *(int32_t*)(b + 1) = (int32_t)((uintptr_t)target - (at + 5));
    return WriteBytes(at, b, 5);
}
static bool SA_PatchSens(uintptr_t at)
{
    if (memcmp((void*)at, SA_SENS_ORIG, sizeof SA_SENS_ORIG) != 0) return false;
    return PatchSensToVar(at);
}

static bool InstallSA()
{
    ClampLimits(15.0f, 70.0f);
    if (CallTarget(SA_SITE_SETFOV) != SA_FN_SETFOV)
    {
        Log("SA: chamada em 0x%08X nao aponta para CDraw::SetFOV (alvo=0x%08X). Mod desativado.",
            (unsigned)SA_SITE_SETFOV, (unsigned)CallTarget(SA_SITE_SETFOV));
        return false;
    }
    bool ok = WriteCall(SA_SITE_SETFOV, (void*)&SA_HookSetFOV);
    bool s1 = false, s2 = false;
    if (gScaleSens)
    {
        s1 = SA_PatchSens(SA_SITE_SENS_PAD);
        s2 = SA_PatchSens(SA_SITE_SENS_MOUSE);
        if (!s1 || !s2) Log("SA sensibilidade: bytes inesperados (analogico=%d, mouse=%d).", (int)s1, (int)s2);
    }
    Log("SA: roda=%d botoes=%d analogico=%d heatseeker=%d. Patch: %s. Sensibilidade: %s",
        (int)gWheel, (int)(gPadKeys && !gStickZoom), (int)gStickZoom, (int)gHeatSeek, ok ? "OK" : "FALHOU",
        gScaleSens ? ((s1 && s2) ? "OK" : "PARCIAL/FALHOU") : "desligada");
    return ok;
}

// =====================================================================================================
BOOL APIENTRY DllMain(HMODULE hm, DWORD reason, LPVOID)
{
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(hm);
    hSelf = hm;

    GetModuleFileNameA(hm, gIni, MAX_PATH);
    char* dot = strrchr(gIni, '.');
    if (dot) strcpy(dot, ".ini"); else strcat(gIni, ".ini");

    gLog = GetPrivateProfileIntA("RocketZoom", "Log", 0, gIni) != 0;
    if (!GetPrivateProfileIntA("RocketZoom", "Enable", 1, gIni)) { Log("Desativado no .ini"); return TRUE; }

    gMinFovCfg = ReadIniFloat("MinFov", 0.0f);
    gMaxFovCfg = ReadIniFloat("MaxFov", 0.0f);
    gSpeed     = ReadIniFloat("Speed", 1.0f);
    if (gSpeed < 0.1f) gSpeed = 0.1f;
    if (gSpeed > 10.0f) gSpeed = 10.0f;
    gWheel     = GetPrivateProfileIntA("RocketZoom", "MouseWheel", 1, gIni) != 0;
    gPadKeys   = GetPrivateProfileIntA("RocketZoom", "PadButtons", 1, gIni) != 0;
    gHeatSeek  = GetPrivateProfileIntA("RocketZoom", "HeatSeeker", 1, gIni) != 0;
    gScaleSens = GetPrivateProfileIntA("RocketZoom", "ScaleSensitivity", 1, gIni) != 0;
    gStickZoom = GetPrivateProfileIntA("RocketZoom", "StickZoom", 0, gIni) != 0;
    gStickDead = GetPrivateProfileIntA("RocketZoom", "StickDeadzone", 30, gIni);
    if (gStickDead < 0) gStickDead = 0;
    if (gStickDead > 120) gStickDead = 120;

    // Identifica o jogo por assinaturas de bytes (leitura segura: enderecos de um jogo nao existem nos outros)
    if (MatchOld(INFO_III))      gGame = G_III;
    else if (MatchOld(INFO_VC))  gGame = G_VC;
    else if (Readable(SA_VERSION_ADDR, 4) && *(uint32_t*)SA_VERSION_ADDR == SA_VERSION_OK) gGame = G_SA;

    if (gGame == G_NONE)
    {
        Log("Jogo/versao nao reconhecidos (suportado: GTA III 1.0, Vice City 1.0, SA 1.0 US). Mod desativado.");
        return TRUE;
    }

    bool ok;
    if (gGame == G_III)      ok = InstallOld(INFO_III);
    else if (gGame == G_VC)  ok = InstallOld(INFO_VC);
    else                     ok = InstallSA();

    Log("RocketZoom v3.2 - %s: patch %s. FOV %.2f..%.2f, velocidade %.2f, sensibilidade com zoom %s, analogico esquerdo %s (zona morta %d)",
        gGame == G_SA ? "GTA SA 1.0 US" : gOld->name, ok ? "OK" : "FALHOU", gMinFov, gMaxFov, gSpeed,
        gScaleSens ? "ligada" : "desligada", gStickZoom ? "ligado" : "desligado", gStickDead);
    return TRUE;
}
