#pragma once
#include "native_access.h"
#include "native_economy.h"
#include "native_world_trade.h"
#include "native_splines.h"
#include "native_sea_geography.h"
#include "native_ports.h"
#include "native_domestic.h"
#include "native_lane_access.h"
#include "goods_snapshot.h"
#include <chrono>
#include <mutex>
#include <atomic>
#include <set>

namespace v3 {
// Only the exact command-runner call site, before its native scope destructor,
// may borrow this range. Observing the same flags elsewhere grants no lease.
inline bool IsNativeCapturePoint(uint64_t caller,const NativeAccessObservation& s) {
  return caller==kRvaCommandScopeReturn && s.phase==4 && s.access==2 && !s.hidden && s.owns==1 && s.context==1;
}
struct NativeSnapshotTiming {
  uint64_t goodsUs = 0;
  uint64_t statesUs = 0;
  uint64_t worldTradeUs = 0;
  uint64_t splinesUs = 0;
  uint64_t domesticUs = 0;
  uint64_t seaGeoUs = 0;
  uint64_t capacitiesUs = 0;
  uint64_t verifyUs = 0;
  uint64_t totalUs = 0;
};
// Used only by the command owner. Freeze the last committed LA and shares for an entire
// game week, including retries and configuration changes within that week.
class NativeEconomyClock {
 public:
  bool Begin(uint64_t world,uint64_t request,uint32_t hour) {
    std::lock_guard<std::mutex> lock(m_mutex);
    const int64_t h=int64_t(hour);
    const bool reset=!m_world || world!=m_world || m_hour<0 || h<m_hour;
    const bool newWeek=!reset && (h/168!=m_hour/168);
    // Explicit Retry() clears m_retryNow on consumption and permits same-hour retries.
    const bool due=reset || newWeek || request!=m_request || m_retryNow || (!m_ready && h!=m_hour);
    m_hour=h;
    if(!due)return false;
    if(reset){m_previous={};m_latest.reset();}
    else if(newWeek && m_latest){m_previous=std::move(*m_latest);m_latest.reset();}
    m_world=world;m_request=request;m_ready=false;m_retryNow=false;
    return true;
  }
  std::map<uint32_t,double> Previous()const{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_previous.la;
  }
  NativeBuyerShares PreviousShares()const{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_previous.shares;
  }
  void Retry(){
    std::lock_guard<std::mutex> lock(m_mutex);
    m_ready=false;m_retryNow=true;
  }
  void Commit(std::map<uint32_t,double> values,NativeBuyerShares shares={}){
    std::lock_guard<std::mutex> lock(m_mutex);
    m_latest=History{std::move(values),std::move(shares)};m_ready=true;m_retryNow=false;
  }
  void Reset(){
    std::lock_guard<std::mutex> lock(m_mutex);
    m_world=0;m_request=0;m_hour=-1;m_ready=false;m_retryNow=false;
    m_previous={};m_latest.reset();
  }
  void Disable(){
    // Clear history when leaving active writes so re-enabling weeks later never promotes stale state.
    std::lock_guard<std::mutex> lock(m_mutex);
    m_world=0;m_request=0;m_hour=-1;m_ready=false;m_retryNow=false;
    m_previous={};m_latest.reset();
  }
  void RestoreState(uint64_t world,int64_t hour,const std::map<uint32_t,double>& previousLa,
                    const NativeBuyerShares& previousShares){
    std::lock_guard<std::mutex> lock(m_mutex);
    if(!world || hour<0)return;
    m_world=world;m_request=0;m_hour=hour;m_ready=false;m_retryNow=true;
    m_previous=History{previousLa,previousShares};
    m_latest=History{previousLa,previousShares};
  }
  int64_t CurrentWeek()const{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_hour>=0?m_hour/168:-1;
  }
  bool Active()const{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_world!=0 && m_hour>=0;
  }
 private:
  mutable std::mutex m_mutex;
  uint64_t m_world=0,m_request=0;
  int64_t m_hour=-1;
  bool m_ready=false,m_retryNow=false;
  struct History {std::map<uint32_t,double> la;NativeBuyerShares shares;};
  History m_previous;
  std::optional<History> m_latest;
};
// Read-only inspection captures when that command enters pause, when the world
// or request changed, or 30 s after the last copy. Commands while already
// paused reuse the last snapshot: repeating whole-world copies at the same
// date blocked the command thread ~390 ms each (four copies in one second).
// Retry a failed copy after one second, not on every subsequent command.
inline bool NativeCaptureDue(bool paused,bool pausedAtLastCommand,uint64_t world,uint64_t attemptedWorld,
                             uint64_t request,uint64_t attemptedRequest,uint64_t now,uint64_t attemptedAt,
                             bool published=true) {
  return (paused && !pausedAtLastCommand) || world!=attemptedWorld || request!=attemptedRequest ||
      (now>=attemptedAt && now-attemptedAt>=(published?30000:1000));
}
struct NativeCaptureRequest {
  // revision is the minimum version allocated for this resident request;
  // each completed-command copy receives its own newer snapshot revision.
  uint64_t world=0,revision=0;
  uint32_t marketOverride=0;
  LogisticsCapacityParams capacityParams;
  std::map<uint32_t,double> previousLa;
  NativeBuyerShares previousShares;
};
// Adapter-only owned batch and independent collection witness. The witness
// reads only our collection epoch, never engine objects or native permissions.
// A producer must freeze the batch and retire its epoch on every invalidation;
// deriving generation/epoch from the batch itself would defeat this guard.
// The producer advances this epoch monotonically; it must never restore an old
// value or reuse the token for a different collection lifetime.
struct NativeLaneAccessInput {
  std::shared_ptr<const NativeLaneAccessBatch> batch;
  uint64_t generation=0;
  std::shared_ptr<const std::atomic<uint64_t>> epoch;
  bool IsCurrent(uint64_t world,uint64_t revision) const {
    return batch && world && revision && generation &&
        batch->scope==NativeLaneAccessScope{world,revision,generation} && epoch && epoch->load()==generation;
  }
};
struct NativeTradeFacts;
struct NativeCaptureResult {
  std::shared_ptr<const EconomySnapshot> snapshot;
  std::shared_ptr<const NativeTradeFacts> facts;
  std::vector<NativeStateEconomy> states;
  GoodsCatalog catalog;
  // Adapter-only identity witnesses; never dereferenced or passed to workers.
  NativeAccessObservation identity;
  uint64_t anchor=0;
  uint32_t anchorId=0;
  // Owned collection witness stays in the adapter/mailbox, outside the worker
  // EconomySnapshot. Retaining the result does not extend the collection epoch.
  std::shared_ptr<const std::atomic<uint64_t>> laneAccessEpoch;
  uint64_t laneAccessGeneration=0;
  bool LaneAccessCurrent() const {
    return laneAccessGeneration?laneAccessEpoch && laneAccessEpoch->load()==laneAccessGeneration:!laneAccessEpoch;
  }
};
inline bool NativeCaptureMatches(const NativeCaptureResult& copy,const NativeAccessObservation& now,
                                uint64_t world,uint64_t revision,uint64_t anchor) {
  return copy.LaneAccessCurrent() && copy.snapshot && now.phase==4 && copy.snapshot->world==world && copy.snapshot->revision==revision &&
      now.machine==copy.identity.machine && now.world==copy.identity.world && now.stateDb==copy.identity.stateDb &&
      anchor && anchor==copy.anchor;
}
class NativeSnapshotMailbox {
 public:
  // Called by the verified native world destructor BEFORE any owned manager
  // is destroyed. Compare owned identity only; never dereference this pointer.
  uint64_t RetireWorld(uint64_t nativeWorld,std::atomic<uint64_t>& world) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if(!nativeWorld || !m_sourceWorld || nativeWorld!=m_source.world)return 0;
    uint64_t expected=m_sourceWorld;
    world.compare_exchange_strong(expected,m_sourceWorld+1);
    const auto epoch=world.load();
    // Replace the resident request, so late old-source publications are
    // rejected while the first paused command can still capture the new world.
    if(m_request && m_request->world<epoch) {
      auto next=std::make_shared<NativeCaptureRequest>(*m_request);next->world=epoch;
      next->previousLa.clear();next->previousShares.clear();m_request=std::move(next);
    }
    m_result.reset();m_error.clear();m_revision=0;m_source={};m_sourceWorld=0;
    return epoch;
  }
  // Bind before copying a replacement source. A UI-detected change may already
  // have advanced the epoch; CAS avoids advancing it for the same change twice.
  uint64_t BindSource(const NativeAccessObservation& source,std::atomic<uint64_t>& world) {
    if(!source.machine || !source.world || !source.stateDb)return 0;
    std::lock_guard<std::mutex> lock(m_mutex);
    if(m_sourceWorld && (m_source.machine!=source.machine || m_source.world!=source.world ||
                        m_source.stateDb!=source.stateDb)) {
      uint64_t expected=m_sourceWorld;
      world.compare_exchange_strong(expected,m_sourceWorld+1);
    }
    m_source=source;m_sourceWorld=world.load();return m_sourceWorld;
  }
  std::shared_ptr<const NativeCaptureRequest> Ensure(std::shared_ptr<const NativeCaptureRequest> request,
                                                     bool refresh = false) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if(request && (!m_request || m_request->world<request->world ||
       (refresh && m_request->world==request->world && m_request->revision<request->revision))) {
      m_request=std::move(request);m_result.reset();m_error.clear();m_revision=0;
    }
    return m_request;
  }
  uint64_t LatestRevision() const {
    // Write hooks only need the invalidation stamp, never the pending result.
    return m_revision.load();
  }
  void Request(std::shared_ptr<const NativeCaptureRequest> request) {
    std::lock_guard<std::mutex> lock(m_mutex);m_request=std::move(request);m_result.reset();m_error.clear();m_revision=0;
  }
  std::shared_ptr<const NativeCaptureRequest> Pending() const {
    std::lock_guard<std::mutex> lock(m_mutex);return m_request;
  }
  bool Ready() const {
    std::lock_guard<std::mutex> lock(m_mutex);return m_result || !m_error.empty();
  }
  bool Requested() const {
    std::lock_guard<std::mutex> lock(m_mutex);return bool(m_request);
  }
  bool Current(const std::shared_ptr<const NativeCaptureRequest>& request) const {
    std::lock_guard<std::mutex> lock(m_mutex);return request && request==m_request;
  }
  bool Publish(const std::shared_ptr<const NativeCaptureRequest>& request,
               std::shared_ptr<const NativeCaptureResult> result,
               const std::function<void()>& prepare={}) {
    std::unique_lock<std::mutex> lock(m_mutex);
    if(!request || request!=m_request || !result || !result->snapshot ||
       result->snapshot->world!=request->world || result->snapshot->revision<request->revision ||
       result->snapshot->revision<=m_revision)return false;
    if(!result->LaneAccessCurrent()){
      m_revision=result->snapshot->revision;m_result.reset();m_error="native lane access retired before publication";return false;
    }
    // Invalidate old writes now, but expose the new capture only with its facts.
    const auto revision=result->snapshot->revision;
    m_revision=revision;m_result.reset();m_error.clear();
    if(prepare){
      lock.unlock();
      prepare();
      lock.lock();
      if(request!=m_request || revision!=m_revision)return false;
      if(!result->LaneAccessCurrent()){m_error="native lane access retired before publication";return false;}
    }
    m_result=std::move(result);return true;
  }
  void Fail(const std::shared_ptr<const NativeCaptureRequest>& request,uint64_t revision,std::string why) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if(request && request==m_request && revision>=request->revision && revision>m_revision){
      m_revision=revision;m_result.reset();m_error=std::move(why);
    }
  }
  std::string TakeError() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if(m_result && !m_result->LaneAccessCurrent()){
      m_result.reset();m_error="native lane access retired before drain";
    }
    auto error=std::move(m_error);m_error.clear();return error;
  }
  std::shared_ptr<const NativeCaptureResult> Take() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if(m_result && !m_result->LaneAccessCurrent()){
      m_result.reset();m_error="native lane access retired before drain";return {};
    }
    return std::move(m_result);
  }
  void Retire(){Request(nullptr);}
 private:
  mutable std::mutex m_mutex;
  std::shared_ptr<const NativeCaptureRequest> m_request;
  std::shared_ptr<const NativeCaptureResult> m_result;
  std::string m_error;
  std::atomic<uint64_t> m_revision{0};
  NativeAccessObservation m_source;
  uint64_t m_sourceWorld=0;
};
// Caller already owns the verified completed-command scope. The only engine
// calls are separately injected adapters, after validating their live inputs.
// The optional strait adapter is unbound in production until its ABI and
// access window are validated. No GUI access or allocation solver runs here.
inline std::shared_ptr<NativeCaptureResult> CopyNativeSnapshot(
    const GoodsMemoryReader& memory,uint64_t module,uint64_t tlsArray,uint64_t caller,
    NativeCaptureRequest request,uint64_t revision,const std::function<bool()>& current,std::string* error=nullptr,
    const NativeTradeSelector& select={},
    const std::function<std::optional<bool>(uint64_t,uint64_t)>& selectAccess={},
    const NativeLaneAccessInput* laneAccess=nullptr,
    const std::function<std::optional<uint32_t>(uint64_t)>& selectHub={},
    NativeSnapshotTiming* timing=nullptr) {
  using Clock = std::chrono::steady_clock;
  const auto totalStart = Clock::now();
  if (timing) *timing = {};
  struct TimingGuard {
    NativeSnapshotTiming* out;
    Clock::time_point start;
    ~TimingGuard() {
      if (out) out->totalUs = uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count());
    }
  } timingGuard{timing, totalStart};
  auto elapsedUs = [](Clock::time_point from) {
    return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - from).count());
  };
  auto fail=[&](const std::string& why)->std::shared_ptr<NativeCaptureResult>{if(error)*error=why;return {};};
  if(!current || !current() || !request.world || !request.revision || revision<request.revision)
    return fail("missing current snapshot request");
  if(laneAccess && (selectAccess || !laneAccess->IsCurrent(request.world,revision)))
    return fail("unavailable or conflicting native lane access input");
  const auto before=ObserveNativeAccess(memory,module,tlsArray);
  if(!before || !IsNativeCapturePoint(caller,*before))return fail("outside completed command scope");
  // The 1.15.0 trade selector signature changed; without a verified adapter,
  // multi-candidate destinations stay explicitly unselected instead of
  // invoking a guessed ABI.
  EconomyReadWindow window(memory);
  const GoodsMemoryReader read=[&](uint64_t a,void* p,size_t n){return window.Read(a,p,n);};
  auto stepStart = Clock::now();
  auto catalog=DecodeThreadGoodsCatalog(read,module,tlsArray);
  if (timing) timing->goodsUs = elapsedUs(stepStart);
  if(!catalog.ok)return fail(catalog.error);
  std::string why;
  stepStart = Clock::now();
  auto states=DecodeNativeTradeStates(read,module,current,&why);
  if(!states){ if (timing) timing->statesUs = elapsedUs(stepStart); return fail(why); }
  auto snapshot=std::make_shared<EconomySnapshot>();snapshot->world=request.world;snapshot->revision=revision;
  if(!PopulateSnapshotGoods(*snapshot,catalog,&why)){ if (timing) timing->statesUs = elapsedUs(stepStart); return fail(why); }
  if (timing) timing->statesUs = elapsedUs(stepStart);
  stepStart = Clock::now();
  auto trade=DecodeNativeWorldTrade(read,module,*states,uint32_t(catalog.goods.size()),current,select,&why,selectHub);
  if (timing) timing->worldTradeUs = elapsedUs(stepStart);
  if(!trade)return fail(why);
  const EconomyReadWindow::Section section{window};
  stepStart = Clock::now();
  auto geometry=DecodeNativeSplineNetwork(section,module,current,&why);
  if (timing) timing->splinesUs = elapsedUs(stepStart);
  if(!geometry)return fail(why);
  stepStart = Clock::now();
  auto domestic=DecodeNativeDomesticSources(section,module,*states,uint32_t(catalog.goods.size()),*geometry,current,&why);
  if(!domestic){ if (timing) timing->domesticUs = elapsedUs(stepStart); return fail(why); }
  if(laneAccess){
    if(!current() || !laneAccess->IsCurrent(request.world,revision)){
      if (timing) timing->domesticUs = elapsedUs(stepStart);
      return fail("native lane access retired before binding");
    }
    std::vector<uint32_t> straits;straits.reserve(trade->straits.size());
    for(const auto& strait:trade->straits)straits.push_back(strait.id);
    auto access=BindNativeLaneAccess(*laneAccess->batch,{request.world,revision,laneAccess->generation},
        domestic->shipping,straits,&why);
    if(!access){ if (timing) timing->domesticUs = elapsedUs(stepStart); return fail(why); }
    domestic->laneStraitAccess=std::move(*access);
  }else if(selectAccess){
    if(!window.Unchanged() || !current()){
      if (timing) timing->domesticUs = elapsedUs(stepStart);
      return fail("domestic inputs changed before access selection");
    }
    auto access=DecodeDomesticStraitAccess(read,module,*domestic,*trade,current,selectAccess,&why);
    if(!access){ if (timing) timing->domesticUs = elapsedUs(stepStart); return fail(why); }
    domestic->straitAccess=std::move(*access);
  }
  trade->domestic=std::make_shared<const NativeDomesticSources>(std::move(*domestic));
  if (timing) timing->domesticUs = elapsedUs(stepStart);
  stepStart = Clock::now();
  auto sea=DecodeNativeSeaGeography(section,module,tlsArray,*states,*trade,current,&why);
  if (timing) timing->seaGeoUs = elapsedUs(stepStart);
  if(!sea)return fail(why);
  stepStart = Clock::now();
  std::set<uint32_t> seaEligibleStates;
  for(const auto& transfer:trade->domestic->portTransfers)seaEligibleStates.insert(transfer.state);
  for(const auto& port:trade->domestic->portAccess)seaEligibleStates.insert(port.state);
  for(const auto& lane:trade->domestic->shipping.lanes){
    if(lane.kind==0 && !lane.provinces.empty()){
      seaEligibleStates.insert(lane.fromState);
      seaEligibleStates.insert(lane.toState);
    }
  }
  auto capacities=DecodeNativeStateCapacities(section,module,before->world,*states,catalog.goods,current,&why,&seaEligibleStates);
  if (timing) timing->capacitiesUs = elapsedUs(stepStart);
  if(!capacities)return fail(why);
  trade->stateCapacities=std::move(*capacities);
  trade->capacityParams=request.capacityParams;
  trade->previousLa=std::move(request.previousLa);
  trade->previousShares=std::move(request.previousShares);
  // This capture marks only current own-state port transfers. The 1.15 regional
  // graphics-hub predicate still exists, but is not copied or used as landing permission here.
  for(const auto& transfer:trade->domestic->portTransfers)sea->stateHubs[transfer.state]=true;
  trade->seaGeography=std::make_shared<const NativeSeaGeography>(std::move(*sea));
  trade->geometry=std::make_shared<const NativeSplineNetwork>(std::move(*geometry));
  snapshot->nativeTrade=std::make_shared<const NativeWorldTradeSnapshot>(std::move(*trade));
  auto result=std::make_shared<NativeCaptureResult>();
  stepStart = Clock::now();
  result->anchorId=states->front().id;
  result->anchor=ReadNativeStateObject(read,module,result->anchorId);
  if(!result->anchor || !window.Unchanged()){
    if (timing) timing->verifyUs = elapsedUs(stepStart);
    return fail("combined snapshot changed during copy");
  }
  const auto after=ObserveNativeAccess(memory,module,tlsArray);
  if (timing) timing->verifyUs = elapsedUs(stepStart);
  if(!after || !IsNativeCapturePoint(caller,*after) || before->machine!=after->machine ||
     before->world!=after->world || before->stateDb!=after->stateDb || before->date!=after->date || !current())
    return fail("completed command identity changed during copy");
  std::map<uint32_t,size_t> markets;
  for(const auto& state:*states)++markets[state.market];
  size_t largest=0;
  for(const auto& [market,count]:markets)if(count>largest){largest=count;snapshot->primaryMarket=market;}
  if(request.marketOverride && markets.count(request.marketOverride))snapshot->primaryMarket=request.marketOverride;
  // Recheck after all copying/validation and before the owned result escapes.
  // Mailbox request identity still has to be checked separately at publication.
  if(laneAccess && (!current() || !laneAccess->IsCurrent(request.world,revision)))
    return fail("native lane access retired during snapshot copy");
  if(laneAccess){result->laneAccessEpoch=laneAccess->epoch;result->laneAccessGeneration=laneAccess->generation;}
  result->snapshot=std::move(snapshot);result->states=std::move(*states);
  result->catalog=std::move(catalog);result->identity=*after;
  if(error)error->clear();return result;
}
} // namespace v3
