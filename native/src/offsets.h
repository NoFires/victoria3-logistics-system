// Victoria 3 1.15.0 profile. All entry RVAs and their first bytes are verified
// against SHA256 473186e8d8deba99...; every address is resolved as base + RVA
// and re-verified at load. The capture hook, renderer, GUI and VFS entries are
// the 1.15 build; the original trade-path selector keeps its old adapter
// disabled because 1.15 changed it to (candidate descriptor, hash).
#pragma once
#include <cstdint>

namespace v3 {

constexpr bool kNativeProfileComplete = true; // 1.15 entry signatures verified
constexpr bool kNativeDiagnosticsVerified = false; // legacy opt-in probes stay off

constexpr const char* kGameVersion = "1.15.1";
constexpr const char* kExpectedExeSha256 =
    "fb4ec0698afd3d3b1a785926d57bd5d68c95a4afd04b56f6bd45abd7a5672b15";

// Discovery source (tools/discover_local.py against the installed executable):
//   RTTI CArrowObject -> constructor, subclass vtables, SetPath, bucket append,
//   render pass, CPdxNewDeleteAllocator singleton.
constexpr uint32_t kRvaArrowCtor          = 0x03AC9CD0;  // CArrowObject::CArrowObject(CPdxArrowType const*)
constexpr uint32_t kRvaCreateSupplyArrow  = 0x02970B30;  // new(0xE0) + base ctor + supply vtable + constants 0xB0..0xDA
constexpr uint32_t kRvaSetPath            = 0x03AC9DB0;  // CArrowObject::SetPath(ArrowPath const*)
constexpr uint32_t kRvaOffsetPathPoints   = 0x03AC94D0;  // ribbon edge generation (used by SetPath)
constexpr uint32_t kRvaBuildVertexBuffer  = 0x03ACA450;  // vertex buffer upload (used by SetPath)
constexpr uint32_t kRvaEnsureConstants    = 0x0296a350;  // per-object constant buffer creation
constexpr uint32_t kRvaGetArrowType       = 0x03AB43F0;  // CAssetFactory::GetArrowType(std::string const*)
constexpr uint32_t kRvaBucketAppend       = 0x03ACAE20;  // append arrow to pass bucket (this, passContext)
constexpr uint32_t kRvaRenderPass         = 0x03ACA060;  // arrow render pass (passContext triple)
constexpr uint32_t kRvaAllocator          = 0x0540ADC0;  // CPdxNewDeleteAllocator singleton
// GUI variable system singleton getter ("GetVariableSystem"). Returns a
// non-polymorphic string->string hash map; probe-only for now (see D17).
constexpr uint32_t kRvaVariableSystem     = 0x03D628D0;
// Script function registration helper; debug probe only (name, flags, callback).
constexpr uint32_t kRvaScriptRegister     = 0x03D86CC0;
// R99/R100: CPartialDailyTickCommand secondary virtual Execute; observation
// only, opt-in. Completion has not yet authorized the economy collector.
constexpr uint32_t kRvaPartialDailyTick   = 0x00CA8690;
constexpr uint32_t kRvaAccessScopeEnd     = 0x03689490;
constexpr uint32_t kRvaCommandScopeReturn = 0x01085F46;
// Native world aggregate destructor; machine+120 owns this exact object.
// Called before any contained manager (including state DB at world+1C10).
constexpr uint32_t kRvaDestroyNativeWorld = 0x014B2770;
// Original full world-market path getter: (current world object, source state,
// destination state). It resolves the current trade group, ranks every retained
// candidate with the original cost/strait rules and returns the chosen path.
// Call only inside CopyNativeSnapshot's completed-command access scope.
constexpr uint32_t kRvaSelectTradePath     = 0x00D0F140;
// Original per-state current world-market hub, including its selected/nearest
// cache checks and native fallback. Read-only; no engine lock is taken.
constexpr uint32_t kRvaWorldMarketHub      = 0x00DAE000;
constexpr uint32_t kRvaTradePathCost       = 0x00D06BC0;
constexpr uint32_t kRvaTradeStraitCost     = 0x00D06A90;
constexpr uint32_t kRvaTradeStraitLookup   = 0x00B0CF60;
// R71 static + R72 live catalog/TLS validation; read-only, never call the
// singleton getter (it may initialize TLS and lock). Context-selected slot only.
constexpr uint32_t kRvaGoodsDatabaseSlots = 0x05432BD8;
constexpr uint32_t kRvaGoodsDatabaseVtable = 0x04786128;
constexpr uint32_t kRvaGoodVtable = 0x04784A90;
// R73: original InformationPanelBar.IsPanelOpen and constructor ownership chain.
// Read-only copied state; no RTTI cast/getter or GUI effect is called.
constexpr uint32_t kRvaInterfaceIdlerGlobal = 0x05C3EF38;
constexpr uint32_t kRvaInterfaceIdlerVtable = 0x046839A8;
constexpr uint32_t kRvaInterfaceGfxVtable = 0x0485bc58;
constexpr uint32_t kRvaInterfaceHandlerVtable = 0x0485AA98;
constexpr uint32_t kRvaMarketPanelVtable = 0x04873210;
constexpr uint32_t kRvaGuiMarketRegistry = 0x05C7A928;
constexpr uint32_t kRvaGuiMarketVtable = 0x0482A028;
constexpr uint32_t kRvaGuiGoodsVtable = 0x0482ABF0;
// Same non-polymorphic string-map template, used by another engine subsystem.
// Read-only research probe target; the GUI variable map is the authority.
constexpr uint32_t kRvaGlobalStringMap    = 0x0595BE60;
constexpr uint32_t kRvaStringMapInsert    = 0x00844D80;  // insert-or-find(map, out, hash, pair)
constexpr uint32_t kRvaStringAssign        = 0x0067B300;  // std::string::assign(dst, src, size)
// Engine-owned asset loading window and its native VFS. Used to register our
// embedded adapters without launcher/playset entries or modified game files.
constexpr uint32_t kRvaPreEnumerateAssets = 0x03E123E0;
constexpr uint32_t kRvaMountData          = 0x03E17820;
constexpr uint32_t kRvaMountAssetPath     = 0x03DFF0B0;
constexpr uint32_t kRvaRefreshAssetRoots  = 0x03E16BD0;
// These are live index handles, NOT pass numbers. Both vanilla arrow submission
// routines load them into the native context before BucketAppend. See
// 0x2945335..0x2945360 and 0x29453AE..0x2945410 on this executable.
constexpr uint32_t kRvaArrowSubmitDomain  = 0x0541CE90;
constexpr uint32_t kRvaArrowSubmitStage   = 0x05418A98;

// Stage 2B / Stage 3 controlled economy write hooks (default disabled).
constexpr uint32_t kRvaStateUpdateAccessAndImpact = 0x00D9DF00;
constexpr uint32_t kRvaStateRebuildOrders         = 0x00D9E180;
constexpr uint32_t kRvaGoodsCounterAdd            = 0x01477BD0;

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
    {kRvaSelectTradePath,   {0x48,0x89,0x5C,0x24,0x08,0x44,0x89,0x44}, "select-trade-path"},
    {kRvaTradePathCost,     {0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x6C}, "trade-path-cost"},
    {kRvaTradeStraitCost,   {0x40,0x53,0x55,0x57,0x48,0x83,0xEC,0x20}, "trade-strait-cost"},
    {kRvaTradeStraitLookup, {0x48,0x83,0xEC,0x58,0x48,0x8B,0x05,0x95}, "trade-strait-lookup"},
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
