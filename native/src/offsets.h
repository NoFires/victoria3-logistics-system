// All addresses are relative to one exact game executable per build.
#pragma once
#include "profile.h"

namespace v3 {

constexpr bool kNativeDiagnosticsVerified = false;
#ifndef FREIGHT_PROFILE_1153
constexpr bool kNativeProfileComplete = true;
constexpr const char* kGameVersion = "1.15.1";
constexpr const char* kExpectedExeSha256 =
    "fb4ec0698afd3d3b1a785926d57bd5d68c95a4afd04b56f6bd45abd7a5672b15";
#else
constexpr bool kNativeProfileComplete = true;
constexpr const char* kGameVersion = "1.15.3";
constexpr const char* kExpectedExeSha256 =
    "e7fe351a1428a6fc402c3c3369e682671a3483c76cebc1969df50c84e8056a25";
#endif

// Discovery source (tools/discover_local.py against the installed executable):
//   RTTI CArrowObject -> constructor, subclass vtables, SetPath, bucket append,
//   render pass, CPdxNewDeleteAllocator singleton.
constexpr uint32_t kRvaArrowCtor          = ProfileValue(0x03AC9CD0, 0x03AF0190);  // CArrowObject::CArrowObject(CPdxArrowType const*)
constexpr uint32_t kRvaCreateSupplyArrow  = ProfileValue(0x02970B30, 0x02995F70);  // new(0xE0) + base ctor + supply vtable + constants 0xB0..0xDA
constexpr uint32_t kRvaSetPath            = ProfileValue(0x03AC9DB0, 0x03AF0270);  // CArrowObject::SetPath(ArrowPath const*)
constexpr uint32_t kRvaOffsetPathPoints   = ProfileValue(0x03AC94D0, 0x03AEF990);  // ribbon edge generation (used by SetPath)
constexpr uint32_t kRvaBuildVertexBuffer  = ProfileValue(0x03ACA450, 0x03AF0910);  // vertex buffer upload (used by SetPath)
constexpr uint32_t kRvaEnsureConstants    = ProfileValue(0x0296a350, 0x0298F790);  // per-object constant buffer creation
constexpr uint32_t kRvaGetArrowType       = ProfileValue(0x03AB43F0, 0x03ADA8B0);  // CAssetFactory::GetArrowType(std::string const*)
constexpr uint32_t kRvaBucketAppend       = ProfileValue(0x03ACAE20, 0x03AF12E0);  // append arrow to pass bucket (this, passContext)
constexpr uint32_t kRvaRenderPass         = ProfileValue(0x03ACA060, 0x03AF0520);  // arrow render pass (passContext triple)
constexpr uint32_t kRvaAllocator          = ProfileValue(0x0540ADC0, 0x05439DC0);  // CPdxNewDeleteAllocator singleton
// GUI variable system singleton getter ("GetVariableSystem"). Returns a
// non-polymorphic string->string hash map; probe-only for now (see D17).
constexpr uint32_t kRvaVariableSystem     = ProfileValue(0x03D628D0, 0x03D89650);
// Script function registration helper; debug probe only (name, flags, callback).
constexpr uint32_t kRvaScriptRegister     = ProfileValue(0x03D86CC0, 0x03DADA40);
// R99/R100: CPartialDailyTickCommand secondary virtual Execute; observation
// only, opt-in. Completion has not yet authorized the economy collector.
constexpr uint32_t kRvaPartialDailyTick   = ProfileValue(0x00CA8690, 0x00CB3DD0);
constexpr uint32_t kRvaAccessScopeEnd     = ProfileValue(0x03689490, 0x036AF950);
constexpr uint32_t kRvaCommandScopeReturn = ProfileValue(0x01085F46, 0x01098026);
// Native world aggregate destructor; machine+120 owns this exact object.
// Called before any contained manager (including state DB at world+1C10).
constexpr uint32_t kRvaDestroyNativeWorld = ProfileValue(0x014B2770, 0x014C5860);
// Original full world-market path getter: (current world object, source state,
// destination state, plus the trading country in 1.15.3). It resolves the current trade group, ranks every retained
// candidate with the original cost/strait rules and returns the chosen path.
// Call only inside CopyNativeSnapshot's completed-command access scope.
constexpr uint32_t kRvaSelectTradePath     = ProfileValue(0x00D0F140, 0x00D1B040);
// Original per-state current world-market hub, including its selected/nearest
// cache checks and native fallback. Read-only; no engine lock is taken.
constexpr uint32_t kRvaWorldMarketHub      = ProfileValue(0x00DAE000, 0x00DBCE00);
constexpr uint32_t kRvaTradePathCost       = ProfileValue(0x00D06BC0, 0x00D11C30);
#ifndef FREIGHT_PROFILE_1153
constexpr uint32_t kRvaTradeStraitCost     = 0x00D06A90;
#else
constexpr uint32_t kRvaTradeStraitCost     = 0x00F3E090;
#endif
constexpr uint32_t kRvaTradeStraitLookup   = ProfileValue(0x00B0CF60, 0x00B189D0);
// R71 static + R72 live catalog/TLS validation; read-only, never call the
// singleton getter (it may initialize TLS and lock). Context-selected slot only.
constexpr uint32_t kRvaGoodsDatabaseSlots = ProfileValue(0x05432BD8, 0x05461BF8);
constexpr uint32_t kRvaGoodsDatabaseVtable = ProfileValue(0x04786128, 0x047AEE20);
constexpr uint32_t kRvaGoodVtable = ProfileValue(0x04784A90, 0x047AD8D8);
// R73: original InformationPanelBar.IsPanelOpen and constructor ownership chain.
// Read-only copied state; no RTTI cast/getter or GUI effect is called.
constexpr uint32_t kRvaInterfaceIdlerGlobal = ProfileValue(0x05C3EF38, 0x05C70D28);
constexpr uint32_t kRvaInterfaceIdlerVtable = ProfileValue(0x046839A8, 0x046ABB70);
constexpr uint32_t kRvaInterfaceGfxVtable = ProfileValue(0x0485bc58, 0x04884DE8);
constexpr uint32_t kRvaInterfaceHandlerVtable = ProfileValue(0x0485AA98, 0x04884590);
constexpr uint32_t kRvaMarketPanelVtable = ProfileValue(0x04873210, 0x0489CE80);
constexpr uint32_t kRvaGuiMarketRegistry = ProfileValue(0x05C7A928, 0x05CACA08);
constexpr uint32_t kRvaGuiMarketVtable = ProfileValue(0x0482A028, 0x048533A8);
constexpr uint32_t kRvaGuiGoodsVtable = ProfileValue(0x0482ABF0, 0x04853F80);
// Same non-polymorphic string-map template, used by another engine subsystem.
// Read-only research probe target; the GUI variable map is the authority.
constexpr uint32_t kRvaGlobalStringMap    = ProfileValue(0x0595BE60, 0);
constexpr uint32_t kRvaStringMapInsert    = ProfileValue(0x00844D80, 0x00848C90);  // insert-or-find(map, out, hash, pair)
constexpr uint32_t kRvaStringAssign        = ProfileValue(0x0067B300, 0x0067F440);  // std::string::assign(dst, src, size)
// Engine-owned asset loading window and its native VFS. Used to register our
// embedded adapters without launcher/playset entries or modified game files.
constexpr uint32_t kRvaPreEnumerateAssets = ProfileValue(0x03E123E0, 0x03E39160);
constexpr uint32_t kRvaMountData          = ProfileValue(0x03E17820, 0x03E3E5A0);
constexpr uint32_t kRvaMountAssetPath     = ProfileValue(0x03DFF0B0, 0x03E25E30);
constexpr uint32_t kRvaRefreshAssetRoots  = ProfileValue(0x03E16BD0, 0x03E3D950);
// These are live index handles, NOT pass numbers. Both vanilla arrow submission
// routines load them into the native context before BucketAppend. See
// 0x2945335..0x2945360 and 0x29453AE..0x2945410 on this executable.
constexpr uint32_t kRvaArrowSubmitDomain  = ProfileValue(0x0541CE90, 0x0544BEB0);
constexpr uint32_t kRvaArrowSubmitStage   = ProfileValue(0x05418A98, 0x05447A90);

// Stage 2B / Stage 3 controlled economy write hooks (single-player default on, multiplayer refused).
constexpr uint32_t kRvaStateUpdateAccessAndImpact = ProfileValue(0x00D9DF00, 0x00DACDD0);
constexpr uint32_t kRvaStateRebuildOrders         = ProfileValue(0x00D9E180, 0x00DAD050);
constexpr uint32_t kRvaGoodsCounterAdd            = ProfileValue(0x01477BD0, 0x0148ACC0);
// 3-state multiplayer role byte (0=SP, 1=Client, 2=Host; 0x0f9ed4d..0x0f9ed6b in 1.15.3); 0 (fail-closed) on 1.15.1.
constexpr uint32_t kRvaMpRole                     = ProfileValue(0, 0x05C9D578);
// GameIsMultiplayer (RVA 0x2038B70) tests the entire DWORD in 1.15.3; 0 (fail-closed) on 1.15.1.
constexpr uint32_t kRvaGameIsMultiplayer          = ProfileValue(0, 0x05C9D6D0);

// Object layout observed from the constructor and both constructor wrappers.
constexpr uint32_t kObjectSize            = 0x000000E0;
constexpr uint32_t kOffType               = 0x50;
constexpr uint32_t kOffPath               = 0x70;
constexpr uint32_t kOffMatrix             = 0x10;
constexpr uint32_t kOffFlags              = 0x5C;
constexpr uint32_t kOffConstantBuffer     = 0x60;
constexpr uint32_t kOffVertexBuffer       = 0x68;
constexpr uint32_t kOffTotalLength        = 0xA8;

// First bytes of each entry point, verified against the running image.
struct Sig { uint32_t rva; uint8_t bytes[8]; const char* name; };
constexpr Sig kSigs[] = {
    {kRvaWorldMarketHub,    {0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x6C}, "world-market-hub"},
#ifndef FREIGHT_PROFILE_1153
    {kRvaSelectTradePath,   {0x48,0x89,0x5C,0x24,0x08,0x44,0x89,0x44}, "select-trade-path"},
    {kRvaTradePathCost,     {0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x6C}, "trade-path-cost"},
    {kRvaTradeStraitCost,   {0x40,0x53,0x55,0x57,0x48,0x83,0xEC,0x20}, "trade-strait-cost"},
    {kRvaTradeStraitLookup, {0x48,0x83,0xEC,0x58,0x48,0x8B,0x05,0x95}, "trade-strait-lookup"},
#else
    {kRvaSelectTradePath,   {0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C}, "select-trade-path"},
    {kRvaTradePathCost,     {0x48,0x8B,0xC4,0x48,0x89,0x48,0x08,0x53}, "trade-path-cost"},
    {kRvaTradeStraitCost,   {0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x74}, "trade-strait-cost"},
    {kRvaTradeStraitLookup, {0x48,0x83,0xEC,0x58,0x48,0x8B,0x05,0xF5}, "trade-strait-lookup"},
#endif
    {kRvaAccessScopeEnd,    {0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B}, "access-scope-end"},
    {kRvaDestroyNativeWorld,{0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74}, "native-world-destructor"},
    {kRvaPartialDailyTick,   {0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41}, "partial-daily-tick"},
    {kRvaPreEnumerateAssets,{0x44,0x89,0x4C,0x24,0x20,0x4C,0x89,0x44}, "pre-enumerate-assets"},
    {kRvaMountData,         {0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74}, "mount-data"},
    {kRvaMountAssetPath,    {0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C}, "mount-asset-path"},
    {kRvaRefreshAssetRoots, {0x40,0x57,0x48,0x83,0xEC,0x20,0x48,0x89}, "refresh-asset-roots"},
    {kRvaCreateSupplyArrow, {0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83}, "supply-arrow-create"},
    {kRvaSetPath,           {0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C}, "set-path"},
    {kRvaEnsureConstants,   {0x48,0x89,0x5C,0x24,0x18,0x48,0x89,0x74}, "ensure-constants"},
    {kRvaGetArrowType,      {0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C}, "get-arrow-type"},
    {kRvaBucketAppend,      {0x48,0x89,0x5C,0x24,0x18,0x57,0x48,0x83}, "bucket-append"},
    {kRvaRenderPass,        {0x48,0x81,0xEC,0x78,0x01,0x00,0x00,0x48}, "render-pass"},
    {kRvaBuildVertexBuffer, {0x48,0x89,0x5C,0x24,0x18,0x48,0x89,0x74}, "build-vertex-buffer"},
    {kRvaVariableSystem,    {0x40,0x53,0x48,0x83,0xEC,0x20,0x65,0x48}, "gui-variable-system"},
    {kRvaStringMapInsert,   {0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74}, "string-map-insert"},
    {kRvaStringAssign,      {0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x6C}, "string-assign"},
    {kRvaStateUpdateAccessAndImpact, {0x48,0x89,0x5C,0x24,0x18,0x48,0x89,0x6C}, "state-update-access-impact"},
    {kRvaStateRebuildOrders,         {0x88,0x54,0x24,0x10,0x55,0x53,0x56,0x57}, "state-rebuild-orders"},
    {kRvaGoodsCounterAdd,            {0x4D,0x85,0xC0,0x0F,0x84,0xC5,0x00,0x00}, "goods-counter-add"},
};

}  // namespace v3
