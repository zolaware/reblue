/**
 * @file    vfs/engine_io.cpp
 * @brief   Engine file IO interception: bdFileExistsCheck / bdFileReadStart are
 *          answered from the mount overlay when it holds the path, and fall
 *          through to the engine's own disc and .ipk IO when it does not.
 *          Disc handling: multi-DVD removal, IO channel scratch buffers, the
 *          shipped pack fallback, and the file load failure dialog.
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 * @license     BSD 3-Clause - see LICENSE
 */
#include "generated/reblue_init.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include <rex/app/app.h>
#include <rex/kernel/function_dispatcher.h>
#include <rex/kernel/thread_state.h>
#include <rex/kernel/title_runtime.h>
#include <rex/logging/log_category.h>
#include <rex/platform/process.h>
#include <rex/ppc/call.h>
#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/types.h>

#include "core/i18n.h"
#include "core/logging.h"
#include "core/mem.h"
#include "platform/platform.h"
#include "vfs/access_log.h"
#include "vfs/file_system.h"
#include "vfs/vfs.h"

// The I/O worker allocates the buffer at op+8 with this, keyed on the
// request's alloc type at op+6, and the resource destructor frees it through
// the matching allocator. Overlay serving stands in for the worker, so it has
// to allocate the same way. The callable must NOT be named
// bdFilePhysicalMallocRead: on ELF the unmangled variable symbol collides with
// the generated weak function alias and hijacks its function table entry.
REX_IMPORT(__imp__bdFilePhysicalMallocRead, guest_bdFilePhysicalMallocRead,
           u32(u32, u32));

// bdFileExistsCheck(path), returning the file size.
REX_IMPORT(__imp__bdFileExistsCheck, guest_bdFileExistsCheck, u32(u32));

// bdFileReadStart(path, request, cb, cbctx).
REX_IMPORT(__imp__bdFileReadStart, guest_bdFileReadStart,
           i32(u32, u32, u32, u32));

namespace bd::vfs {
namespace {

// Guest ReadRequest object: bdFileReadStart's second argument, filled in by
// ServeReadRequest for overlay-served reads.
constexpr u32 kReadRequestComplete = 2;
constexpr u32 kNoIOChannel = 0;

struct BdFileReadRequest_t {
  be_u32 status;
  u8 _pad004[0x06 - 0x04];
  be_u16 allocType; // bdFilePhysicalMallocRead key
  be_u32 buffer;    // dest VA, null = server allocates
  be_u32 fileSize;
  be_u32 ioChannel; // least-loaded IO channel bdFileReadStart enqueues onto
};
static_assert(offsetof(BdFileReadRequest_t, status) == 0x00);
static_assert(offsetof(BdFileReadRequest_t, allocType) == 0x06);
static_assert(offsetof(BdFileReadRequest_t, buffer) == 0x08);
static_assert(offsetof(BdFileReadRequest_t, fileSize) == 0x0C);
static_assert(offsetof(BdFileReadRequest_t, ioChannel) == 0x10);

// BD routes every fatal file load failure into bdFileErrorHandler: black
// screen plus XAM dirty disc UI, and the XAM calls are stubbed, so natively it
// hangs. bdIOThreadReadFile returns 0 for both failure modes and feeds all
// three of its callers, so record the failed path there and replace
// bdFileErrorHandler with a host messagebox naming the file.

// Localized full path of the most recent file the IO worker failed to read.
// Written on the IO thread, read on the thread that hits the fatal handler.
std::mutex g_failedFileMutex;
std::string g_lastFailedFile;

constexpr size_t kPathMax = 260;

// BdIOOp_t::mode, picked by bdFileOpenReadSync. Only the resident pack mode is
// one reblue ever writes.
constexpr u32 kIOModePackResident = 2;
constexpr u32 kIONotCompressed = 0;
constexpr u32 kIONoPackNode = 0;
constexpr u32 kIONothingLeftToRead = 0;

// The engine's IO op, allocated by bdFileReadStart. Not the caller's
// ReadRequest, which that function takes as its own argument and parks at
// +0x144. bdPathLocalize writes the path inline.
struct BdIOOp_t {
  be_u32 mode;
  be_u32 packNode;     // released once the read finishes
  be_u32 allocType;    // bdFilePhysicalMallocRead key
  be_u32 priority;     // IO channel load weight
  char path[kPathMax]; // localized, NUL-terminated
  be_u32 handle;
  be_u32 buffer;   // destination, allocated by the open
  be_u32 source;   // resident-pack source
  be_u32 readSize; // bytes still to read or copy
  be_u32 fileSize; // uncompressed size, reported to the caller
  be_u32 compressed;
  be_u32 retryFlag;
  be_u32 offset;
  be_u32 chunkSize;
  be_u32 doneSize;
  be_u32 callback; // cb(request, callbackCtx)
  be_u32 callbackCtx;
  be_u32 request; // caller's ReadRequest, 0 once cancelled
  be_u32 next;    // channel queue link
};
static_assert(offsetof(BdIOOp_t, path) == 0x010);
static_assert(offsetof(BdIOOp_t, handle) == 0x114);
static_assert(offsetof(BdIOOp_t, buffer) == 0x118);
static_assert(offsetof(BdIOOp_t, readSize) == 0x120);
static_assert(offsetof(BdIOOp_t, fileSize) == 0x124);
static_assert(offsetof(BdIOOp_t, compressed) == 0x128);
static_assert(offsetof(BdIOOp_t, request) == 0x144);
REX_STATIC_ASSERT_SIZE(BdIOOp_t, 0x14C);

std::string OpPath(u32 op_addr) {
  const auto *op = bd::mem::at<const BdIOOp_t>(op_addr);
  if (!op)
    return {};
  return std::string(op->path, ::strnlen(op->path, kPathMax));
}

// bdFileSystemInit gives only IO channel 0 a scratch buffer. Compressed pack
// reads stage through it and each ReadFile chunk is clamped to
// min(remaining, scratchSize), so a compressed read routed to channels 1-3
// computes chunk = 0 and spins the worker forever. An area transition can
// discard a read's enqueue-time Priority pack hit and route it there. The
// scratch comes from the engine's read buffer allocator and is never freed,
// since channels live for the process. It is installed on the channel's own
// worker thread, so nothing races the field.

struct IOChannel_t {
  u8 _pad000[0x30];
  be_u32 index;       // logged for diagnostics
  be_u32 scratch_ptr; // guest VA of the channel scratch buffer
  be_u32 scratch_size;
};
static_assert(offsetof(IOChannel_t, index) == 0x30);
static_assert(offsetof(IOChannel_t, scratch_ptr) == 0x34);
static_assert(offsetof(IOChannel_t, scratch_size) == 0x38);

constexpr u32 kIOScratchSize = 0x200000; // match channel 0

void AllocateChannelScratch(u32 channel) {
  auto *ch = bd::mem::at<IOChannel_t>(channel);
  if (!ch || ch->scratch_ptr)
    return;
  const u32 buf = guest_bdFilePhysicalMallocRead(1, kIOScratchSize);
  const u32 idx = ch->index;
  if (!buf) {
    REXBD_ERROR("disc IO channel {} scratch alloc failed, compressed reads "
             "on this channel would hang",
             idx);
    return;
  }
  ch->scratch_ptr = buf;
  ch->scratch_size = kIOScratchSize;
}

FileSource SourceOf(MountKind kind) {
  switch (kind) {
  case MountKind::Generated:
    return FileSource::Virtual;
  case MountKind::Loose:
    return FileSource::Mod;
  case MountKind::Archive:
    return FileSource::DLC;
  case MountKind::ShippedPack:
    return FileSource::Pack;
  }
  return FileSource::Missing;
}

// Complete a guest ReadRequest with 'content'. A caller that pre-allocated its
// own buffer at op+8 expects the data written IN PLACE. When op+8 is null,
// allocate as the native I/O worker does, through bdFilePhysicalMallocRead(
// allocType, size) keyed on op+6, so the resource destructor frees through the
// matching allocator. Any other heap (or rewriting op+6) makes that free a
// no-op and leaks the buffer on every load. Returns false only when an
// allocation was needed and failed.
bool ServeReadRequest(u32 req_addr, const std::vector<u8> &content) {
  const u32 size = static_cast<u32>(content.size());
  auto *req = bd::mem::at<BdFileReadRequest_t>(req_addr);
  if (!req)
    return false;
  if (!req->buffer) {
    const u16 alloc_type = req->allocType;
    const u32 guest_buf = guest_bdFilePhysicalMallocRead(alloc_type, size);
    if (!guest_buf)
      return false;
    req->buffer = guest_buf;
  }
  std::memcpy(bd::mem::at<u8>(req->buffer), content.data(), size);
  req->status = kReadRequestComplete;
  req->fileSize = size;
  // An overlay-served read never enters a channel queue.
  req->ioChannel = kNoIOChannel;
  return true;
}

// The native I/O worker completes a load by filling the ReadRequest fields and
// invoking bdFileReadStart's callback. That callback runs the resource's
// derived vf04, the only code that parses the bytes and clears the async
// wrapper busy bit, so an overlay that skips it leaves every
// bdAsyncRequestPoll waiter spinning. The replay is deferred to poll time
// because LoadBinary__ctor re-sets the busy bit after bdFileReadStart returns,
// and the derived vtable is not installed until the base ctor does, so a
// synchronous fire would hit the base nullsub and be re-marked busy.
struct PendingCompletion {
  u32 cb;
  u32 cbctx;
  u32 request;
  u32 tid;
};

std::mutex g_pendingMutex;
std::vector<PendingCompletion> g_pending;
std::atomic<u32> g_pendingCount{0};
thread_local bool g_draining = false;

void DeferCompletion(u32 request, u32 cb, u32 cbctx) {
  if (!cb)
    return; // simple readers pass cb==0, nothing to complete
  std::lock_guard lock(g_pendingMutex);
  g_pending.push_back(
      {cb, cbctx, request, rex::kernel::ThreadState::GetBoundThreadID()});
  g_pendingCount.store(static_cast<u32>(g_pending.size()),
                       std::memory_order_release);
}

void DrainCompletions() {
  if (g_draining || g_pendingCount.load(std::memory_order_acquire) == 0)
    return;
  rex::kernel::TitleRuntime *title = REX_RUNTIME();
  if (!title)
    return;
  g_draining = true;
  const u32 tid = rex::kernel::ThreadState::GetBoundThreadID();
  for (;;) {
    PendingCompletion pc;
    {
      std::lock_guard lock(g_pendingMutex);
      auto it = std::find_if(
          g_pending.begin(), g_pending.end(),
          [tid](const PendingCompletion &p) { return p.tid == tid; });
      if (it == g_pending.end())
        break;
      pc = *it;
      g_pending.erase(it);
      g_pendingCount.store(static_cast<u32>(g_pending.size()),
                           std::memory_order_release);
    }
    // cb(r3=request, r4=cbctx) on the thread's register file.
    if (auto *fn = title->FindFunction(pc.cb).value_or(nullptr))
      rex::ppc::HostToGuestCall<void>(fn, pc.request, pc.cbctx);
  }
  g_draining = false;
}

} // namespace

void VFS::ResetPendingReads() {
  std::lock_guard lock(g_pendingMutex);
  g_pending.clear();
  g_pendingCount.store(0, std::memory_order_release);
}

} // namespace bd::vfs

u32 bdFileExistsCheck_hook(u32 pathVA) {
  auto &vfs = bd::vfs::VFS::Get();

  const auto key =
      bd::vfs::Key::FromGuestPath(bd::mem::cstr(pathVA)).Localized();
  auto &log = vfs.Log();
  auto answer = [&](const bd::vfs::StatResult &hit) {
    log.Record(key.string(), bd::vfs::SourceOf(hit.kind));
    return static_cast<u32>(hit.size);
  };

  if (auto hit = vfs.Files().Stat(key))
    return answer(*hit);

  if (const u32 result = guest_bdFileExistsCheck(pathVA)) {
    log.RecordEngineHit(key.string());
    return result;
  }

  // A path the engine cannot find may still be shipped in a pack it has not
  // registered, and the existence check has to agree with what the read would get.
  if (auto hit = vfs.Files().Stat(key, bd::vfs::Tier::Fallback))
    return answer(*hit);

  log.Record(key.string(), bd::vfs::FileSource::Missing);
  return 0;
}

REX_HOOK(bdFileExistsCheck, bdFileExistsCheck_hook);

i32 bdFileReadStart_hook(u32 pathVA, u32 request, u32 cb, u32 cbctx) {
  auto &vfs = bd::vfs::VFS::Get();

  const auto key =
      bd::vfs::Key::FromGuestPath(bd::mem::cstr(pathVA)).Localized();
  auto &log = vfs.Log();
  auto hit = vfs.Files().Read(key);

  // A serve failure falls through to the engine rather than failing the read,
  // so a broken overlay degrades to the shipped file instead of a load hang.
  if (hit && !bd::vfs::ServeReadRequest(request, hit->bytes)) {
    REXBD_ERROR("vfs no guest buffer for '{}' ({} bytes) from mount '{}'",
             key.str(), hit->bytes.size(), hit->mount);
    hit.reset();
  }

  if (!hit) {
    const i32 result = guest_bdFileReadStart(pathVA, request, cb, cbctx);
    if (result)
      log.RecordEngineHit(key.string());
    else
      log.Record(key.string(), bd::vfs::FileSource::Missing);
    return result;
  }

  log.Record(key.string(), bd::vfs::SourceOf(hit->kind));
  bd::vfs::DeferCompletion(request, cb, cbctx);
  return 1;
}

REX_HOOK(bdFileReadStart, bdFileReadStart_hook);

// bdFileReadStart's async completion is normally driven by the native I/O
// worker. Overlay-served reads defer the completion callback and replay it
// here, the universal poll chokepoint every resource loader waits on.
REX_DETOUR(bdAsyncRequestPoll, u32, (u32 request)) {
  bd::vfs::DrainCompletions();
  return original(request);
}

REX_MIDASM_BRANCH(bdSkipDiscNumberStore, ()) { return true; }
REX_MIDASM_AT(bdSkipDiscNumberStore, kbdSkipDiscNumberStore, before,
              kbdSkipDiscNumberStore_Target);

// Mode 0 wants the disc only for an exact match of stage (category, combined
// number, chapter), mode 1 wants the disc of the current chapter. A one disc
// install answers 0 for mode 0 and disc 1 for mode 1.
u32 bdGetDiscForStage_hook(u32 mode, [[maybe_unused]] u32 stage) {
  return (mode == 0) ? 0 : 1;
}

REX_HOOK(bdGetDiscForStage, bdGetDiscForStage_hook);

// bdIOThreadReadFile (worker channel, IO op). Returns 0 on
// file-not-found or read error, 1 on success.
REX_DETOUR(bdIOThreadReadFile, u32, (u32 channel, u32 op)) {
  bd::vfs::AllocateChannelScratch(channel);

  const u32 result = original(channel, op);
  if (result || !op)
    return result;

  std::string path = bd::vfs::OpPath(op);
  {
    std::lock_guard lock(bd::vfs::g_failedFileMutex);
    bd::vfs::g_lastFailedFile = path;
  }
  REXBD_ERROR("disc file read failed: '{}' ({})", path,
           rex::platform::DescribeResourceUse());
  return result;
}

// A request of total size 0 reaches ReadFile with r5 = 0 (0-byte files ship on
// disc, e.g. pack\game_startse.ipk) and the read loop's retry bail covers only
// pack reads, so a direct file spins the IO worker forever. Returning true
// jumps to the success continuation, where bytesRead is already 0.
//
// Only safe when the request TOTAL is 0. A chunk clamped to a zero scratch size
// also arrives with r5 = 0 and would spin on that jump, but
// AllocateChannelScratch above kills it at the source.
REX_MIDASM_BRANCH(bdZeroLengthReadGuard, (u32 readLength, u32 opAddr)) {
  if (readLength != 0)
    return false;
  static rex::log::OncePerKey<1> logged;
  REXBD_WARN_ONCE(logged, 0, "disc zero-length read guarded (recovering): '{}'",
                  bd::vfs::OpPath(opAddr));
  return true;
}
REX_MIDASM_AT(bdZeroLengthReadGuard, kbdZeroLengthReadGuard, before,
              kbdZeroLengthReadGuard_Target, r5, r31);

// bdFileOpenReadSync returns 0 only when the path is in no registered pack and
// opens as no file, the last point before bdIOThreadReadFile turns that into
// the fatal handler above, so the Fallback tier belongs here.
REX_DETOUR(bdFileOpenReadSync, u32, (u32 opAddr)) {
  auto *op = bd::mem::at<bd::vfs::BdIOOp_t>(opAddr);

  const u32 result = original(opAddr);
  if (result)
    return result;

  if (!op || !op->request)
    return result; // cancelled, nothing left to complete

  const auto key = bd::vfs::Key::FromGuestPath(op->path).Localized();
  auto hit = bd::vfs::VFS::Get().Files().Read(key, bd::vfs::Tier::Fallback);
  if (!hit)
    return result;

  const u32 size = static_cast<u32>(hit->bytes.size());
  const u32 buffer = guest_bdFilePhysicalMallocRead(op->allocType, size);
  if (!buffer) {
    REXBD_ERROR("disc no buffer for '{}' ({} bytes) from mount '{}'", key.str(),
             size, hit->mount);
    return result;
  }
  std::memcpy(bd::mem::at<u8>(buffer), hit->bytes.data(), size);

  // Handed back as an already-resident pack read: the bytes are in place, so
  // there is nothing left for the worker to copy and no pack node to release.
  op->mode = bd::vfs::kIOModePackResident;
  op->packNode = bd::vfs::kIONoPackNode;
  op->buffer = buffer;
  op->source = buffer;
  op->readSize = bd::vfs::kIONothingLeftToRead;
  op->fileSize = size;
  op->compressed = bd::vfs::kIONotCompressed;

  bd::vfs::VFS::Get().Log().Record(key.string(), bd::vfs::FileSource::Pack);
  return 1;
}

// bdFileErrorHandler, natively a black screen thread then
// XamShowDirtyDiscErrorUI + reboot. Fully replaced.
void bdFileErrorHandler_hook() {
  std::string file;
  {
    std::lock_guard lock(bd::vfs::g_failedFileMutex);
    file = bd::vfs::g_lastFailedFile;
  }

  REXBD_ERROR("disc file-load fatal, failed file: '{}'",
           file.empty() ? "<unknown>" : file);

  const std::string body =
      file.empty() ? bd::I18N::Get().Text("error.file_load.body")
                   : bd::I18N::Get().Fmt("error.file_load.body_file", file);

  bd::platform::HostUI::ShowFatal(
      bd::I18N::Get().Text("error.file_load.title"), body);
  rex::app::RequestShutdown(1);
}
REX_HOOK(bdFileErrorHandler, bdFileErrorHandler_hook);
