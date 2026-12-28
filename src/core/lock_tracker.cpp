#include "linkobs/core/lock_tracker.hpp"

#include <algorithm>
#include <atomic>
#include <utility>

namespace linkobs {
namespace {

constexpr std::size_t kMaxReports = 64U;

UntrackedLock& report_lock() {
  static UntrackedLock instance;
  return instance;
}

std::vector<std::string>& report_sink() {
  static std::vector<std::string> instance;
  return instance;
}

std::atomic<std::uint64_t>& violation_count() {
  static std::atomic<std::uint64_t> count{0};
  return count;
}

void record(std::string report) {
  violation_count().fetch_add(1U, std::memory_order_relaxed);
  std::lock_guard<UntrackedLock> guard(report_lock());
  auto& sink = report_sink();
  if (sink.size() >= kMaxReports) {
    sink.erase(sink.begin());
  }
  sink.push_back(std::move(report));
}

#if LINKOBS_LOCK_TRACKING

/// What a thread holds. Plain storage without a destructor: some toolchains run
/// the destructors of thread local objects after their storage is gone.
struct ThreadLocks {
  static constexpr std::size_t kMaxHeld = 32U;
  static constexpr std::size_t kMaxName = 64U;

  char name[kMaxName];
  LockClass held[kMaxHeld];
  std::size_t depth;

  [[nodiscard]] std::string label() const {
    return name[0] == '\0' ? std::string{"unnamed"} : std::string{name};
  }
};
thread_local ThreadLocks g_thread{};

[[nodiscard]] std::string describe(LockClass value) { return std::string{to_string(value)}; }

void note_acquire(LockClass lock_class) {
  if (lock_class == LockClass::None) {
    return;
  }
  if (g_thread.depth > 0U && g_thread.depth <= ThreadLocks::kMaxHeld) {
    const LockClass top = g_thread.held[g_thread.depth - 1U];
    if (top == lock_class) {
      record(std::string{"reentrant acquisition of lock class '"} + describe(lock_class) +
             "' on thread '" + g_thread.label() + "'");
    } else if (static_cast<int>(lock_class) < static_cast<int>(top)) {
      record(std::string{"out-of-order acquisition: lock class '"} + describe(lock_class) +
             "' acquired while holding '" + describe(top) + "' on thread '" + g_thread.label() + "'");
    }
  }
  if (g_thread.depth < ThreadLocks::kMaxHeld) {
    g_thread.held[g_thread.depth] = lock_class;
  }
  ++g_thread.depth;
}

void note_release(LockClass lock_class) {
  if (lock_class == LockClass::None) {
    return;
  }
  if (g_thread.depth == 0U) {
    record(std::string{"release of lock class '"} + describe(lock_class) +
           "' with no acquisition on thread '" + g_thread.label() + "'");
    return;
  }
  --g_thread.depth;
  if (g_thread.depth >= ThreadLocks::kMaxHeld) {
    return;
  }
  if (g_thread.held[g_thread.depth] != lock_class) {
    record(std::string{"unbalanced release of lock class '"} + describe(lock_class) +
           "' while holding '" + describe(g_thread.held[g_thread.depth]) + "' on thread '" +
           g_thread.label() + "'");
  }
}

#else

void note_acquire(LockClass /*lock_class*/) {}
void note_release(LockClass /*lock_class*/) {}

#endif

}  // namespace

std::string_view to_string(LockClass lock_class) noexcept {
  switch (lock_class) {
    case LockClass::None:
      return "none";
    case LockClass::RuntimeLifecycle:
      return "runtime-lifecycle";
    case LockClass::ObservatoryState:
      return "observatory-state";
    case LockClass::Diagnostics:
      return "diagnostics";
    case LockClass::IngestQueue:
      return "ingest-queue";
    case LockClass::Transport:
      return "transport";
  }
  return "unknown";
}

void set_current_thread_name(std::string_view name) {
#if LINKOBS_LOCK_TRACKING
  const std::size_t length = std::min(name.size(), ThreadLocks::kMaxName - 1U);
  std::copy_n(name.data(), length, g_thread.name);
  g_thread.name[length] = '\0';
#else
  (void)name;
#endif
}

std::uint64_t lock_violation_count() noexcept {
  return violation_count().load(std::memory_order_relaxed);
}

std::vector<std::string> lock_violation_reports() {
  std::lock_guard<UntrackedLock> guard(report_lock());
  return report_sink();
}

void reset_lock_tracking() noexcept {
  violation_count().store(0U, std::memory_order_relaxed);
  {
    std::lock_guard<UntrackedLock> guard(report_lock());
    report_sink().clear();
  }
#if LINKOBS_LOCK_TRACKING
  g_thread.depth = 0U;
#endif
}

LockScope::LockScope(LockClass lock_class) noexcept : lock_class_(lock_class) {
  note_acquire(lock_class_);
}

LockScope::~LockScope() { note_release(lock_class_); }

void TrackedLock::lock() {
  mutex_.lock();
  note_acquire(lock_class_);
}

void TrackedLock::unlock() {
  note_release(lock_class_);
  mutex_.unlock();
}

bool TrackedLock::try_lock() {
  if (!mutex_.try_lock()) {
    return false;
  }
  note_acquire(lock_class_);
  return true;
}

}  // namespace linkobs
