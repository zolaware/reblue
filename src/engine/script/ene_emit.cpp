/**
 * @file    engine/script/ene_emit.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/script/ene_emit.h"

#include <cstring>
#include <span>
#include <vector>

#include <rex/ppc/hook.h>

#include "core/memory_helpers.h"
#include "engine/script/scene_file.h"

// What EneTeam runs on the etl bytes it copied: every offset becomes an
// address and the average weight is worked out.
REX_IMPORT(__imp__EneTeam__LinkTeams, LinkTeams, void(u32));

namespace bd::engine {

namespace {

constexpr u32 kTeamsLoaded = 2;
constexpr u32 kMaxTeamWalk = 4096;
constexpr u32 kMaxTeamEnemyWalk = 64;

} // namespace

std::vector<SceneTeam> EneEmit::Teams() const {
  std::vector<SceneTeam> teams;
  const auto *emit = Self<const EneEmit_t>();
  if (!emit || static_cast<u32>(emit->team.loadState) != kTeamsLoaded)
    return teams;
  const auto *header =
      mem::try_at<const TeamFileHeader_t>(static_cast<u32>(emit->team.teams));
  if (!header)
    return teams;

  const u32 count = header->teamCount;
  u32 at = header->firstTeam;
  while (teams.size() < count && teams.size() < kMaxTeamWalk) {
    const auto *record = mem::try_at<const TeamRecord_t>(at);
    if (!record)
      break;
    SceneTeam team;
    team.weight = record->weight;
    u32 member = record->firstMember;
    while (team.enemies.size() < kMaxTeamEnemyWalk) {
      const auto *enemy = mem::try_at<const TeamMemberRecord_t>(member);
      if (!enemy)
        break;
      team.enemies.push_back({static_cast<u32>(enemy->enemy),
                              static_cast<u32>(enemy->slot),
                              static_cast<u32>(enemy->unknown04)});
      member = enemy->nextMember;
    }
    teams.push_back(std::move(team));
    at = record->nextTeam;
  }
  return teams;
}

bool EneEmit::SetTeams(std::span<const u8> file) {
  const u32 emitAddress = Address();
  auto *emit = Self<EneEmit_t>();
  if (!emit || static_cast<u32>(emit->team.loadState) != kTeamsLoaded ||
      file.size() < sizeof(TeamFileHeader_t))
    return false;

  const u32 size = static_cast<u32>(file.size());
  const u32 fresh = mem::TitleAlloc(size);
  u8 *target = mem::try_at<u8>(fresh);
  if (!target || !mem::readable(fresh, size)) {
    mem::TitleFree(fresh);
    return false;
  }
  std::memcpy(target, file.data(), file.size());

  const u32 old = emit->team.teams;
  emit->team.teams = fresh;
  LinkTeams(emitAddress + static_cast<u32>(offsetof(EneEmit_t, team)));
  mem::TitleFree(old);
  return true;
}

} // namespace bd::engine
