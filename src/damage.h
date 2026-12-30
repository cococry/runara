#pragma once

#include "runara/runara.h"

enum { RN_DAMAGE_RECTS = 64, RN_DAMAGE_HISTORY = 8 };

struct rn_damage_box_t {
  int32_t x1, y1, x2, y2;
};

struct rn_damage_region_t {
  struct rn_damage_box_t boxes[RN_DAMAGE_RECTS];
  struct rn_damage_box_t bounds;
  unsigned               count;
  bool                   collapsed;
};

struct rn_damage_history_t {
  struct {
    struct rn_damage_region_t region;
    uint64_t                  submission;
  } entries[RN_DAMAGE_HISTORY];
  unsigned next, count;
};

struct rn_damage_target_t {
  struct rn_damage_state_t  *owner;
  struct rn_damage_target_t *next;
  struct rn_present_impl_t   present;
  struct rn_damage_history_t history;
  uint32_t                   width, height;
};

struct rn_damage_state_t {
  struct rn_damage_target_t *targets, *selected, *frame_target;
  struct rn_damage_t         input;
  struct rn_damage_region_t  scene, repair;
  bool                       scissor, replay_scissors;
  bool                       input_set, skipped, partial, presented_with_damage;
};

void rn_damage_region_full(struct rn_damage_region_t *region, uint32_t width,
                           uint32_t height);
bool rn_damage_region_is_full(const struct rn_damage_region_t *region,
                              uint32_t width, uint32_t height);
void rn_damage_region_from_damage(struct rn_damage_region_t *region,
                                  const struct rn_damage_t  *damage,
                                  uint32_t width, uint32_t height);
void rn_damage_history_save(struct rn_damage_history_t      *history,
                            const struct rn_damage_region_t *region,
                            uint64_t                         submission);
bool rn_damage_history_repair_age(const struct rn_damage_history_t *history,
                                  struct rn_damage_region_t        *repair,
                                  unsigned                          age);
bool rn_damage_history_repair_submission(
    const struct rn_damage_history_t *history,
    struct rn_damage_region_t *repair, uint64_t submission);

void rn_damage_prepare(struct rn_damage_state_t *damage, uint32_t width,
                       uint32_t height, bool invalidate);
void rn_damage_set_repair_kind(struct rn_damage_state_t *damage);
void rn_damage_state_fini(struct rn_state_t *state);
const struct rn_damage_box_t *
rn_damage_first_box(const struct rn_damage_region_t *repair,
                    struct rn_rect_t rect);
