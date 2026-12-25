/**
 * @file    gpu/reflection_visibility.h
 * @brief   Counts the visible samples of the draws that read the stage's plane
 *          reflection, for the pass that renders it.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <memory>

#include <rex/types.h>
#include <rex/utility.h>

namespace bd::gpu {

class CommandList;
struct GuestTexture;
struct VideoState;

// Hidden takes state().mutex. Every other call needs it held.
class ReflectionVisibility : public rex::NonCopyable {
public:
  static ReflectionVisibility &Get();

  // HiddenLocked for the texture at a title address. With reset it starts over
  // first.
  static bool Hidden(u32 texture, bool reset);
  // True once no draw showed a pixel of the texture for several frames in a
  // row. A new texture starts over, and null is never hidden.
  bool HiddenLocked(const GuestTexture *texture);
  // Starts over, for a change that makes the texture's content wrong.
  void Reset();

  // After a command list begins, outside a render pass.
  void BeginList(CommandList &cmd, u32 slot);
  // Around the draw call, once the draw's state is bound. End is called only
  // after a Begin that returned true.
  bool BeginDraw(const VideoState &s);
  void EndDraw(CommandList &cmd);
  // Before the list that presents ends.
  void EndFrame(CommandList &cmd, u32 slot);
  // After the slot's fence signaled.
  void Collect(u32 slot);

private:
  struct Queries;

  ReflectionVisibility();
  ~ReflectionVisibility();

  bool CreateQueries();
  bool AnyVisible(u32 slot) const;

  std::unique_ptr<Queries> queries_;
  const GuestTexture *texture_ = nullptr;
  u32 hiddenFrames_ = 0;
  // The slot whose queries the open list can use, or -1.
  i32 activeSlot_ = -1;
  u32 used_ = 0;
  // A draw that got no query counts as visible.
  bool uncounted_ = false;
};

} // namespace bd::gpu
