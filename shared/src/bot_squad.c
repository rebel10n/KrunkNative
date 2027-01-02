// Squad coordination layer for KrunkNative C11 NextBots (shared/include/bot_squad.h).
// Strictly respects bot_sense perception (zero wallhack: never reads unperceived enemy positions).
#include <bot_squad.h>
#include <bots.h>
#include <bot_sense.h>
#include <math.h>
#include <string.h>

static float sq_d2d(const vec3 a, const vec3 b) { return kn_hypotf_inline(a.x - b.x, a.z - b.z); }

static int sq_is_team_mode(const Game *game) {
    return game && game->mode && game->mode->config.teams;
}

static BotSquadBoard *sq_board(GameBots *bots, const int team) {
    if (!bots || team < 1 || team >= BOT_SQUAD_TEAMS) return NULL;
    return &bots->squad_boards[team];
}

static const BotSquadBoard *sq_board_const(const GameBots *bots, const int team) {
    if (!bots || team < 1 || team >= BOT_SQUAD_TEAMS) return NULL;
    return &bots->squad_boards[team];
}

#define SQ_PLAYER_MAP_CAP 256 // power of 2 open-addressed UID table built per tick
#define SQ_ROLE_PUSH_INTERVAL_MS 250.0f

static float s_role_push_timer_ms[BOT_SQUAD_TEAMS];

typedef struct {
    int uid; // -1 = empty
    const Player *player;
} SqPlayerEntry;

typedef struct {
    SqPlayerEntry entries[SQ_PLAYER_MAP_CAP];
    int overflow;
} SqPlayerMap;

static unsigned int sq_uid_hash(const int uid) {
    return ((unsigned int) uid * 2654435761u) & (SQ_PLAYER_MAP_CAP - 1);
}

static void sq_player_map_build(SqPlayerMap *map, const Game *game) {
    for (int i = 0; i < SQ_PLAYER_MAP_CAP; i++) {
        map->entries[i].uid = -1;
        map->entries[i].player = NULL;
    }
    map->overflow = 0;
    if (!game) return;
    for (size_t i = 0; i < game->player_count; i++) {
        const Player *p = game->players[i];
        if (!p || p->uid < 0) continue;
        unsigned int slot = sq_uid_hash(p->uid);
        int inserted = 0;
        for (int probe = 0; probe < SQ_PLAYER_MAP_CAP; probe++) {
            SqPlayerEntry *e = &map->entries[slot];
            if (e->uid < 0 || e->uid == p->uid) {
                e->uid = p->uid;
                e->player = p;
                inserted = 1;
                break;
            }
            slot = (slot + 1) & (SQ_PLAYER_MAP_CAP - 1);
        }
        if (!inserted) map->overflow = 1;
    }
}

static const Player *sq_find_player(const Game *game, const SqPlayerMap *map, const int uid) {
    if (uid < 0) return NULL;
    if (map) {
        unsigned int slot = sq_uid_hash(uid);
        for (int probe = 0; probe < SQ_PLAYER_MAP_CAP; probe++) {
            const SqPlayerEntry *e = &map->entries[slot];
            if (e->uid < 0) {
                if (!map->overflow) return NULL;
                break;
            }
            if (e->uid == uid) return e->player;
            slot = (slot + 1) & (SQ_PLAYER_MAP_CAP - 1);
        }
        if (!map->overflow) return NULL;
    }
    if (!game) return NULL;
    for (size_t i = 0; i < game->player_count; i++) {
        const Player *p = game->players[i];
        if (p && p->uid == uid) return p;
    }
    return NULL;
}

const char *bot_squad_role_name(const BotSquadRole role) {
    switch (role) {
        case BOT_SQUAD_ROLE_POINT: return "Point";
        case BOT_SQUAD_ROLE_SUPPORT: return "Support";
        case BOT_SQUAD_ROLE_FLANKER: return "Flanker";
        case BOT_SQUAD_ROLE_OBJECTIVE: return "ObjectiveHolder";
        case BOT_SQUAD_ROLE_LURKER: return "Lurker";
    }
    return "Point";
}

const char *bot_squad_behaviour_name(const BotSquadBehaviour beh) {
    switch (beh) {
        case BOT_BEH_NONE: return "None";
        case BOT_BEH_TRADE_ON_CONTACT: return "TradeOnContact";
        case BOT_BEH_ROTATE_ON_CALLOUT: return "RotateOnCallout";
        case BOT_BEH_HOLD_ANGLE: return "HoldAngle";
        case BOT_BEH_AVOID_OVEREXTEND: return "AvoidOverextend";
        case BOT_BEH_BREAK_PUSH: return "BreakPushUtility";
        case BOT_BEH_RETREAT_OUTNUMBERED: return "RetreatWhenOutnumbered";
    }
    return "None";
}

void bot_squad_member_reset(BotSquadMember *m, const int bot_id) {
    if (!m) return;
    memset(m, 0, sizeof(*m));
    m->role = BOT_SQUAD_ROLE_POINT;
    m->state = BOT_SQUAD_STATE_ADVANCING;
    m->behaviour = BOT_BEH_NONE;
    m->flank_side = (bot_id & 1) ? 1.0f : -1.0f;
    m->flank_timer_ms = 3000.0f + (float) ((bot_id >= 0 ? bot_id : -bot_id) % 8) * 500.0f;
    m->claimed_target_uid = -1;
}

void bot_squad_reset(GameBots *bots) {
    if (!bots) return;
    for (int t = 0; t < BOT_SQUAD_TEAMS; t++) {
        s_role_push_timer_ms[t] = 0.0f;
        BotSquadBoard *b = &bots->squad_boards[t];
        memset(b, 0, sizeof(*b));
        b->team = t;
        b->focus_uid = -1;
        b->obj_holder_uid = -1;
        for (int i = 0; i < BOT_SQUAD_MAX_ENEMIES; i++) b->enemies[i].uid = -1;
        for (int i = 0; i < BOT_SQUAD_MAX_CLAIMS; i++) b->claims[i].target_uid = -1;
    }
    for (int i = 0; i < bots->count; i++) {
        bot_squad_member_reset(&bots->list[i].squad, bots->list[i].id);
    }
}

void bot_squad_release_claims_by(BotSquadBoard *board, const int uid) {
    if (!board || uid < 0) return;
    int w = 0;
    for (int i = 0; i < board->claim_count; i++) {
        if (board->claims[i].claimant_uid == uid || board->claims[i].target_uid == uid) continue;
        if (w != i) board->claims[w] = board->claims[i];
        w++;
    }
    board->claim_count = w;
}

int bot_squad_is_claimed_by_other(const BotSquadBoard *board, const int bot_uid, const int target_uid) {
    if (!board || target_uid < 0) return 0;
    if (board->focus_uid == target_uid) return 0; // Focus target is explicitly shared for focus fire.
    for (int i = 0; i < board->claim_count; i++) {
        const BotSquadClaim *c = &board->claims[i];
        if (c->target_uid == target_uid && c->claimant_uid != bot_uid && board->now_ms < c->expires_at_ms) {
            return 1;
        }
    }
    return 0;
}

int bot_squad_try_claim(BotSquadBoard *board, const int bot_uid, const int target_uid) {
    if (!board || bot_uid < 0 || target_uid < 0) return 0;
    for (int i = 0; i < board->claim_count; i++) {
        BotSquadClaim *c = &board->claims[i];
        if (c->target_uid == target_uid) {
            if (c->claimant_uid == bot_uid || board->now_ms >= c->expires_at_ms) {
                c->claimant_uid = bot_uid;
                c->claimed_at_ms = board->now_ms;
                c->expires_at_ms = board->now_ms + BOT_SQUAD_CLAIM_TTL_MS;
                return 1;
            }
            return 0;
        }
    }
    if (board->claim_count >= BOT_SQUAD_MAX_CLAIMS) return 0;
    BotSquadClaim *c = &board->claims[board->claim_count++];
    c->target_uid = target_uid;
    c->claimant_uid = bot_uid;
    c->claimed_at_ms = board->now_ms;
    c->expires_at_ms = board->now_ms + BOT_SQUAD_CLAIM_TTL_MS;
    return 1;
}

static BotSquadEnemy *sq_find_enemy(BotSquadBoard *board, const int uid) {
    for (int i = 0; i < board->enemy_count; i++) {
        if (board->enemies[i].uid == uid) return &board->enemies[i];
    }
    return NULL;
}

static const BotSquadEnemy *sq_find_enemy_const(const BotSquadBoard *board, const int uid) {
    for (int i = 0; i < board->enemy_count; i++) {
        if (board->enemies[i].uid == uid) return &board->enemies[i];
    }
    return NULL;
}

static BotSquadEnemy *sq_upsert_enemy(BotSquadBoard *board, const int uid) {
    BotSquadEnemy *e = sq_find_enemy(board, uid);
    if (e) return e;
    if (board->enemy_count < BOT_SQUAD_MAX_ENEMIES) {
        e = &board->enemies[board->enemy_count++];
        memset(e, 0, sizeof(*e));
        e->uid = uid;
        e->first_spotter_uid = -1;
        return e;
    }
    // Evict oldest entry.
    int oldest = 0;
    for (int i = 1; i < board->enemy_count; i++) {
        if (board->enemies[i].seen_at_ms < board->enemies[oldest].seen_at_ms) oldest = i;
    }
    e = &board->enemies[oldest];
    memset(e, 0, sizeof(*e));
    e->uid = uid;
    e->first_spotter_uid = -1;
    return e;
}

void bot_squad_on_death(Game *game, GameBots *bots, const Player *victim, const Player *killer) {
    if (!sq_is_team_mode(game) || !bots || !victim) return;
    BotSquadBoard *v_board = sq_board(bots, victim->team);
    if (v_board) {
        bot_squad_release_claims_by(v_board, victim->uid);
        if (killer && killer->uid != victim->uid && killer->team != victim->team) {
            if (v_board->kill_count < BOT_SQUAD_MAX_KILLS) {
                BotSquadKill *k = &v_board->kills[v_board->kill_count++];
                k->time_ms = v_board->now_ms;
                k->victim_uid = victim->uid;
                k->killer_uid = killer->uid;
                k->killer_pos = killer->position;
                k->traded = 0;
            }
            // Post killer callout to victim's team blackboard so Support can execute TradeOnContact.
            BotSquadEnemy *e = sq_upsert_enemy(v_board, killer->uid);
            if (e) {
                e->last_seen = killer->position;
                e->seen_at_ms = v_board->now_ms;
                e->health = killer->health;
                e->max_health = (float) (killer->max_health > 0 ? killer->max_health : 100);
                if (e->first_spotter_uid < 0) e->first_spotter_uid = victim->uid;
            }
        }
    }
    // If killer's team had a pending trade against victim, mark it traded.
    if (killer && killer->team != victim->team) {
        BotSquadBoard *k_board = sq_board(bots, killer->team);
        if (k_board) {
            bot_squad_release_claims_by(k_board, victim->uid);
            for (int i = k_board->kill_count - 1; i >= 0; i--) {
                BotSquadKill *k = &k_board->kills[i];
                if (!k->traded && k->killer_uid == victim->uid &&
                    (k_board->now_ms - k->time_ms) <= BOT_SQUAD_TRADE_WINDOW_MS) {
                    k->traded = 1;
                    break;
                }
            }
        }
    }
}

static void sq_assign_roles(const Game *game, GameBots *bots, BotSquadBoard *board) {
    int indices[GAME_BOTS_MAX];
    int n = 0;
    for (int i = 0; i < bots->count && n < GAME_BOTS_MAX; i++) {
        GameBot *b = &bots->list[i];
        if (!b->player || !b->player->active || b->player->team != board->team) continue;
        indices[n++] = i;
    }
    if (n == 0) return;

    // Sort deterministically by bot->uid.
    for (int i = 0; i < n; i++) {
        for (int j = i + 1; j < n; j++) {
            if (bots->list[indices[j]].uid < bots->list[indices[i]].uid) {
                int tmp = indices[i];
                indices[i] = indices[j];
                indices[j] = tmp;
            }
        }
    }

    unsigned char assigned[GAME_BOTS_MAX];
    memset(assigned, 0, sizeof(assigned));

    vec3 front_pos = board->centroid;
    const BotSquadEnemy *fe = board->focus_uid >= 0 ? sq_find_enemy_const(board, board->focus_uid) : NULL;
    if (fe) front_pos = fe->last_seen;
    else if (board->enemy_count > 0) front_pos = board->enemies[0].last_seen;
    else if (board->obj_active) front_pos = board->obj_pos;

    // 1. ObjectiveHolder when objective is active (closest healthy member to objective).
    if (board->obj_active) {
        int best_k = -1;
        float best_score = 1e30f;
        for (int k = 0; k < n; k++) {
            const GameBot *b = &bots->list[indices[k]];
            const Player *p = b->player;
            const float hp_frac = p->max_health > 0 ? p->health / (float) p->max_health : 1.0f;
            const float s = sq_d2d(p->position, board->obj_pos) - hp_frac * 50.0f;
            if (s < best_score) {
                best_score = s;
                best_k = k;
            }
        }
        if (best_k >= 0) {
            bots->list[indices[best_k]].squad.role = BOT_SQUAD_ROLE_OBJECTIVE;
            assigned[best_k] = 1;
        }
    }

    // 2. Point: healthiest / closest to threat front.
    int point_k = -1;
    {
        float best_score = 1e30f;
        for (int k = 0; k < n; k++) {
            if (assigned[k]) continue;
            const Player *p = bots->list[indices[k]].player;
            const float hp_frac = p->max_health > 0 ? p->health / (float) p->max_health : 1.0f;
            const float s = sq_d2d(p->position, front_pos) - hp_frac * 80.0f;
            if (s < best_score) {
                best_score = s;
                point_k = k;
            }
        }
        if (point_k >= 0) {
            bots->list[indices[point_k]].squad.role = BOT_SQUAD_ROLE_POINT;
            assigned[point_k] = 1;
        }
    }

    // 3. Support: closest remaining alive bot to Point.
    if (point_k >= 0) {
        const vec3 point_pos = bots->list[indices[point_k]].player->position;
        int sup_k = -1;
        float best_d = 1e30f;
        for (int k = 0; k < n; k++) {
            if (assigned[k]) continue;
            const float d = sq_d2d(bots->list[indices[k]].player->position, point_pos);
            if (d < best_d) {
                best_d = d;
                sup_k = k;
            }
        }
        if (sup_k >= 0) {
            bots->list[indices[sup_k]].squad.role = BOT_SQUAD_ROLE_SUPPORT;
            assigned[sup_k] = 1;
        }
    }

    // 4. Flanker: next unassigned bot.
    for (int k = 0; k < n; k++) {
        if (assigned[k]) continue;
        bots->list[indices[k]].squad.role = BOT_SQUAD_ROLE_FLANKER;
        assigned[k] = 1;
        break;
    }

    // 5. Remaining bots: Lurker.
    for (int k = 0; k < n; k++) {
        if (assigned[k]) continue;
        bots->list[indices[k]].squad.role = BOT_SQUAD_ROLE_LURKER;
        assigned[k] = 1;
    }
    (void) game;
}

void bot_squad_tick(Game *game, GameBots *bots, const float dt_ms) {
    if (!sq_is_team_mode(game) || !bots) return;

    SqPlayerMap pmap;
    sq_player_map_build(&pmap, game);

    for (int t = 1; t < BOT_SQUAD_TEAMS; t++) {
        BotSquadBoard *board = &bots->squad_boards[t];
        board->team = t;
        board->now_ms += dt_ms;

        // 1. Compute team centroid and alive count.
        vec3 sum = {0.0f, 0.0f, 0.0f};
        int alive = 0;
        for (size_t i = 0; i < game->player_count; i++) {
            const Player *p = game->players[i];
            if (!p || !p->active || p->team != t) continue;
            sum.x += p->position.x;
            sum.y += p->position.y;
            sum.z += p->position.z;
            alive++;
        }
        board->alive_count = alive;
        if (alive > 0) {
            board->centroid = (vec3) {sum.x / (float) alive, sum.y / (float) alive, sum.z / (float) alive};
        }

        // Check active objective from any bot's objective module (Hardpoint / Dom / CTF).
        board->obj_active = 0;
        board->obj_holder_uid = -1;
        for (int i = 0; i < bots->count; i++) {
            const GameBot *b = &bots->list[i];
            if (!b->player || !b->player->active || b->player->team != t) continue;
            if (b->objective.kind == BOT_GOAL_HILL || b->objective.kind == BOT_GOAL_ZONE ||
                b->objective.kind == BOT_GOAL_SITE || b->objective.kind == BOT_GOAL_BOMB) {
                board->obj_active = 1;
                board->obj_pos = b->objective.goal;
                if (b->objective.arrived) board->obj_holder_uid = b->uid;
                break;
            }
        }

        // 2. Aggregate ONLY perceived threats from alive team bots' bot_sense tables (zero wallhack).
        for (int i = 0; i < board->enemy_count; i++) {
            board->enemies[i].visible_now = 0;
            board->enemies[i].spotter_count = 0;
            board->enemies[i].first_spotter_uid = -1;
        }
        for (int i = 0; i < bots->count; i++) {
            GameBot *b = &bots->list[i];
            if (!b->player || !b->player->active || b->player->team != t) continue;
            b->squad.flank_timer_ms -= dt_ms;
            if (b->squad.flank_timer_ms <= 0.0f) {
                b->squad.flank_side = -b->squad.flank_side;
                b->squad.flank_timer_ms = 6000.0f;
            }
            for (int j = 0; j < BOT_SENSE_THREATS; j++) {
                const BotThreat *th = &b->sense.threats[j];
                if (th->uid < 0 || th->aware_at < 0.0f || th->given_up) continue;
                const Player *ep = sq_find_player(game, &pmap, th->uid);
                if (!ep || !ep->active || ep->team == t) continue;
                BotSquadEnemy *e = sq_upsert_enemy(board, th->uid);
                if (!e) continue;
                if (th->visible) {
                    e->last_seen = th->known;
                    e->velocity = th->velocity;
                    e->seen_at_ms = board->now_ms;
                    e->health = ep->health;
                    e->max_health = (float) (ep->max_health > 0 ? ep->max_health : 100);
                    e->visible_now = 1;
                    e->spotter_count++;
                    if (e->first_spotter_uid < 0) e->first_spotter_uid = b->uid;
                } else if (board->now_ms - e->seen_at_ms > 500.0f) {
                    e->last_seen = th->known;
                    e->seen_at_ms = board->now_ms;
                    if (e->first_spotter_uid < 0) e->first_spotter_uid = b->uid;
                }
            }
        }

        // Prune dead or stale enemies.
        int ew = 0;
        int fresh_n = 0;
        for (int i = 0; i < board->enemy_count; i++) {
            const BotSquadEnemy *e = &board->enemies[i];
            const Player *ep = sq_find_player(game, &pmap, e->uid);
            if (!ep || !ep->active || (board->now_ms - e->seen_at_ms) > BOT_SQUAD_MEMORY_MS) continue;
            if ((board->now_ms - e->seen_at_ms) <= BOT_SQUAD_CALLOUT_FRESH_MS) fresh_n++;
            if (ew != i) board->enemies[ew] = *e;
            ew++;
        }
        board->enemy_count = ew;
        board->known_enemy_count = fresh_n;

        // Throttle push_detected and role assignment to 250 ms cadence per team.
        s_role_push_timer_ms[t] -= dt_ms;
        const int run_role_push = (s_role_push_timer_ms[t] <= 0.0f);
        if (run_role_push) s_role_push_timer_ms[t] = SQ_ROLE_PUSH_INTERVAL_MS;

        // Detect coordinated enemy push (2+ fresh enemies within 185 u).
        if (run_role_push) {
            board->push_detected = 0;
            for (int i = 0; i < board->enemy_count && !board->push_detected; i++) {
                if ((board->now_ms - board->enemies[i].seen_at_ms) > BOT_SQUAD_FOCUS_FRESH_MS) continue;
                for (int j = i + 1; j < board->enemy_count; j++) {
                    if ((board->now_ms - board->enemies[j].seen_at_ms) > BOT_SQUAD_FOCUS_FRESH_MS) continue;
                    if (sq_d2d(board->enemies[i].last_seen, board->enemies[j].last_seen) <= 185.0f) {
                        board->push_detected = 1;
                        break;
                    }
                }
            }
        }

        // 3. Prune expired kills and claims.
        int kw = 0;
        for (int i = 0; i < board->kill_count; i++) {
            if ((board->now_ms - board->kills[i].time_ms) <= BOT_SQUAD_TRADE_WINDOW_MS) {
                if (kw != i) board->kills[kw] = board->kills[i];
                kw++;
            }
        }
        board->kill_count = kw;

        int cw = 0;
        for (int i = 0; i < board->claim_count; i++) {
            const BotSquadClaim *c = &board->claims[i];
            const Player *cl = sq_find_player(game, &pmap, c->claimant_uid);
            const Player *tg = sq_find_player(game, &pmap, c->target_uid);
            if (!cl || !cl->active || !tg || !tg->active || board->now_ms >= c->expires_at_ms) continue;
            if (cw != i) board->claims[cw] = *c;
            cw++;
        }
        board->claim_count = cw;

        // 4. Select team focus target by threat + low HP + multi-spotter + objective proximity.
        const int prev_focus = board->focus_uid;
        int best_uid = -1;
        float best_score = -1e30f;
        for (int i = 0; i < board->enemy_count; i++) {
            const BotSquadEnemy *e = &board->enemies[i];
            if ((board->now_ms - e->seen_at_ms) > BOT_SQUAD_FOCUS_FRESH_MS) continue;
            const float hp_frac = CLAMP(e->health / (e->max_health > 1.0f ? e->max_health : 100.0f), 0.0f, 1.0f);
            const float low_hp = (1.0f - hp_frac) * 3.5f;
            const float spotters = (float) e->spotter_count * 1.5f;
            const float vis = e->visible_now ? 2.0f : 0.0f;
            const float obj_b = (board->obj_active && sq_d2d(e->last_seen, board->obj_pos) <= 110.0f) ? 2.0f : 0.0f;
            const float prox = 150.0f / (sq_d2d(e->last_seen, board->centroid) + 40.0f);
            const float hyst = (e->uid == prev_focus) ? 0.75f : 0.0f;
            const float sc = low_hp + spotters + vis + obj_b + prox + hyst;
            if (sc > best_score) {
                best_score = sc;
                best_uid = e->uid;
            }
        }
        board->focus_uid = best_uid;

        // 5. Assign roles deterministically from room state.
        if (run_role_push) sq_assign_roles(game, bots, board);
    }
}

static const BotSquadKill *sq_pending_trade(const BotSquadBoard *board) {
    for (int i = board->kill_count - 1; i >= 0; i--) {
        const BotSquadKill *k = &board->kills[i];
        if (!k->traded && (board->now_ms - k->time_ms) <= BOT_SQUAD_TRADE_WINDOW_MS) {
            return k;
        }
    }
    return NULL;
}

int bot_squad_select_target(const Game *game, GameBots *bots, GameBot *bot,
                            const Player *self, const int current_uid, const int ignore_uid) {
    if (!sq_is_team_mode(game) || !bots || !bot || !self) return -1;
    BotSquadBoard *board = sq_board(bots, self->team);
    if (!board) return -1;

    // Priority 1: Trade killer if visible to this bot.
    const BotSquadKill *tr = sq_pending_trade(board);
    if (tr && tr->killer_uid != ignore_uid && bot_sense_visible(&bot->sense, tr->killer_uid)) {
        bot->squad.state = BOT_SQUAD_STATE_TRADING;
        bot->squad.behaviour = BOT_BEH_TRADE_ON_CONTACT;
        return tr->killer_uid;
    }

    // Priority 2: Team focus target if visible to this bot (focus fire!).
    if (board->focus_uid >= 0 && board->focus_uid != ignore_uid &&
        bot_sense_visible(&bot->sense, board->focus_uid)) {
        bot->squad.state = BOT_SQUAD_STATE_ENGAGING;
        return board->focus_uid;
    }

    // Priority 3: If current target is claimed by another living teammate (and not focus), try to switch to an unclaimed visible threat.
    if (current_uid >= 0 && bot_squad_is_claimed_by_other(board, self->uid, current_uid)) {
        for (int j = 0; j < BOT_SENSE_THREATS; j++) {
            const BotThreat *th = &bot->sense.threats[j];
            if (th->uid < 0 || th->uid == ignore_uid || !th->visible) continue;
            if (!bot_squad_is_claimed_by_other(board, self->uid, th->uid)) {
                bot_squad_release_claims_by(board, self->uid);
                bot_squad_try_claim(board, self->uid, th->uid);
                bot->squad.claimed_target_uid = th->uid;
                return th->uid;
            }
        }
    }
    return -1;
}

int bot_squad_should_suppress(const Game *game, const GameBots *bots,
                              const GameBot *bot, const Player *self) {
    if (!sq_is_team_mode(game) || !bots || !bot || !self) return 0;
    const BotSquadBoard *board = sq_board_const(bots, self->team);
    if (!board) return 0;
    if (board->push_detected &&
        (bot->squad.role == BOT_SQUAD_ROLE_SUPPORT || bot->squad.role == BOT_SQUAD_ROLE_FLANKER)) {
        return 1;
    }
    const float hp_frac = self->max_health > 0 ? self->health / (float) self->max_health : 1.0f;
    if (hp_frac < 0.42f && board->known_enemy_count > board->alive_count) {
        return 1;
    }
    return 0;
}

int bot_squad_goal(const Game *game, GameBots *bots, GameBot *bot,
                   const Player *self, vec3 *out_goal, int *out_hold_angle, vec3 *out_look_at) {
    if (!sq_is_team_mode(game) || !bots || !bot || !self || !out_goal) return 0;
    BotSquadBoard *board = sq_board(bots, self->team);
    if (!board) return 0;
    if (out_hold_angle) *out_hold_angle = 0;
    bot->squad.behaviour = BOT_BEH_NONE;

    // Find nearest alive teammate.
    const Player *nearest_ally = NULL;
    float nearest_ally_d = 1e30f;
    for (size_t i = 0; i < game->player_count; i++) {
        const Player *p = game->players[i];
        if (!p || !p->active || p->uid == self->uid || p->team != self->team) continue;
        const float d = sq_d2d(self->position, p->position);
        if (d < nearest_ally_d) {
            nearest_ally_d = d;
            nearest_ally = p;
        }
    }

    const float hp_frac = self->max_health > 0 ? self->health / (float) self->max_health : 1.0f;
    // 1. RetreatWhenOutnumbered
    if (nearest_ally && hp_frac < 0.48f && board->alive_count < board->known_enemy_count) {
        bot->squad.state = BOT_SQUAD_STATE_RETREATING;
        bot->squad.behaviour = BOT_BEH_RETREAT_OUTNUMBERED;
        *out_goal = nearest_ally->position;
        return 1;
    }

    // 2. TradeOnContact (Support or nearest alive teammate pushes killer callout).
    const BotSquadKill *tr = sq_pending_trade(board);
    if (tr) {
        int is_trader = (bot->squad.role == BOT_SQUAD_ROLE_SUPPORT);
        if (!is_trader) {
            const float my_d = sq_d2d(self->position, tr->killer_pos);
            is_trader = 1;
            for (int i = 0; i < bots->count; i++) {
                const GameBot *o = &bots->list[i];
                if (o == bot || !o->player || !o->player->active || o->player->team != self->team) continue;
                if (sq_d2d(o->player->position, tr->killer_pos) < my_d - 1.0f) {
                    is_trader = 0;
                    break;
                }
            }
        }
        if (is_trader) {
            bot->squad.state = BOT_SQUAD_STATE_TRADING;
            bot->squad.behaviour = BOT_BEH_TRADE_ON_CONTACT;
            *out_goal = tr->killer_pos;
            return 1;
        }
    }

    const BotSquadEnemy *fe = board->focus_uid >= 0 ? sq_find_enemy_const(board, board->focus_uid) : NULL;

    // 3. Role-driven shared-blackboard routing.
    switch (bot->squad.role) {
        case BOT_SQUAD_ROLE_POINT:
            if (nearest_ally && nearest_ally_d > BOT_SQUAD_OVEREXTEND_DIST && board->known_enemy_count >= 2 && fe) {
                bot->squad.state = BOT_SQUAD_STATE_HOLDING_ANGLE;
                bot->squad.behaviour = BOT_BEH_AVOID_OVEREXTEND;
                *out_goal = (vec3) {
                    (self->position.x + nearest_ally->position.x) * 0.5f,
                    self->position.y,
                    (self->position.z + nearest_ally->position.z) * 0.5f,
                };
                if (out_hold_angle) *out_hold_angle = 1;
                if (out_look_at) *out_look_at = fe->last_seen;
                return 1;
            }
            if (fe && !bot_sense_visible(&bot->sense, fe->uid)) {
                bot->squad.state = BOT_SQUAD_STATE_ROTATING;
                bot->squad.behaviour = BOT_BEH_ROTATE_ON_CALLOUT;
                *out_goal = fe->last_seen;
                return 1;
            }
            break;

        case BOT_SQUAD_ROLE_SUPPORT:
            if (fe) {
                bot->squad.state = BOT_SQUAD_STATE_ROTATING;
                bot->squad.behaviour = BOT_BEH_ROTATE_ON_CALLOUT;
                *out_goal = fe->last_seen;
                return 1;
            }
            if (nearest_ally && nearest_ally_d > BOT_SQUAD_SUPPORT_DIST * 1.4f) {
                bot->squad.state = BOT_SQUAD_STATE_ADVANCING;
                *out_goal = nearest_ally->position;
                return 1;
            }
            break;

        case BOT_SQUAD_ROLE_FLANKER:
            // Pick an unclaimed secondary enemy if available, else perpendicular flank on focus target.
            for (int i = 0; i < board->enemy_count; i++) {
                const BotSquadEnemy *e = &board->enemies[i];
                if (e->uid == board->focus_uid) continue;
                if ((board->now_ms - e->seen_at_ms) > BOT_SQUAD_CALLOUT_FRESH_MS) continue;
                if (!bot_squad_is_claimed_by_other(board, self->uid, e->uid)) {
                    bot_squad_try_claim(board, self->uid, e->uid);
                    bot->squad.claimed_target_uid = e->uid;
                    bot->squad.state = BOT_SQUAD_STATE_FLANKING;
                    bot->squad.behaviour = BOT_BEH_ROTATE_ON_CALLOUT;
                    *out_goal = e->last_seen;
                    return 1;
                }
            }
            if (fe) {
                const float dx = fe->last_seen.x - board->centroid.x;
                const float dz = fe->last_seen.z - board->centroid.z;
                const float len = kn_hypotf_inline(dx, dz) > 1.0f ? kn_hypotf_inline(dx, dz) : 1.0f;
                const float px = (-dz / len) * bot->squad.flank_side * BOT_SQUAD_FLANK_OFFSET;
                const float pz = (dx / len) * bot->squad.flank_side * BOT_SQUAD_FLANK_OFFSET;
                const vec3 flank = {fe->last_seen.x + px, fe->last_seen.y, fe->last_seen.z + pz};
                bot->squad.state = BOT_SQUAD_STATE_FLANKING;
                bot->squad.behaviour = BOT_BEH_ROTATE_ON_CALLOUT;
                *out_goal = sq_d2d(self->position, flank) < 35.0f ? fe->last_seen : flank;
                return 1;
            }
            break;

        case BOT_SQUAD_ROLE_LURKER:
            if (fe) {
                if (out_hold_angle) *out_hold_angle = 1;
                if (out_look_at) *out_look_at = fe->last_seen;
                if (sq_d2d(self->position, fe->last_seen) <= BOT_SQUAD_LURK_RANGE && fe->visible_now) {
                    bot->squad.state = BOT_SQUAD_STATE_HOLDING_ANGLE;
                    bot->squad.behaviour = BOT_BEH_HOLD_ANGLE;
                    *out_goal = self->position;
                } else {
                    bot->squad.state = BOT_SQUAD_STATE_ROTATING;
                    bot->squad.behaviour = BOT_BEH_ROTATE_ON_CALLOUT;
                    *out_goal = fe->last_seen;
                }
                return 1;
            }
            break;

        case BOT_SQUAD_ROLE_OBJECTIVE:
            // Let bot_objective.c handle objective navigation; if arrived, HoldAngle faces focus callout.
            if (fe && bot->objective.arrived) {
                bot->squad.state = BOT_SQUAD_STATE_HOLDING_OBJ;
                bot->squad.behaviour = BOT_BEH_HOLD_ANGLE;
                if (out_hold_angle) *out_hold_angle = 1;
                if (out_look_at) *out_look_at = fe->last_seen;
                *out_goal = self->position;
                return 1;
            }
            break;
    }

    return 0;
}
