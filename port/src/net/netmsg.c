#include <string.h>
#include <stdio.h>
#include <math.h>
#include "types.h"
#include "data.h"
#include "bss.h"
#include "lib/main.h"
#include "lib/mtx.h"
#include "lib/model.h"
#include "game/mplayer/mplayer.h"
#include "game/chr.h"
#include "game/chraction.h"
#include "game/body.h"
#include "game/modelmgr.h"
#include "lib/ailist.h"
#include "net/netchr.h"
#include "net/netlag.h"
#include "net/nethud.h"
#include "net/netjoin.h"
#include "net/netrocket.h"
#include "game/prop.h"
#include "game/propobj.h"
#include "game/player.h"
#include "game/playermgr.h"
#include "game/bondgun.h"
#include "game/game_0b0fd0.h"
#include "game/inv.h"
#include "game/menu.h"
#include "game/setup.h"
#include "game/setuputils.h"
#include "game/modelmgr.h"
#include "game/propsnd.h"
#include "game/lv.h"
#include "game/title.h"
#include "game/pdmode.h"
#include "system.h"
#include "romdata.h"
#include "fs.h"
#include "console.h"
#include "net/net.h"
#include "net/netbuf.h"
#include "net/netmsg.h"
#include "game/mpstats.h"
#include "game/dlights.h"
#include "hudext.h"

/* utils */

static inline u32 netbufReadHidden(struct netbuf *buf)
{
	u32 hidden = netbufReadU32(buf);

	// swap owner player numbers to match server
	const u8 ownerclid = (hidden & 0xf0000000) >> 28;
	if (ownerclid < NET_MAX_CLIENTS) {
		const u8 ownerplayernum = g_NetClients[ownerclid].playernum;
		hidden = (hidden & 0x0fffffff) | (ownerplayernum << 28);
	}

	return hidden;
}

static inline u32 netbufWriteRooms(struct netbuf *buf, const s16 *rooms, const s32 num)
{
	for (s32 i = 0; i < num; ++i) {
		netbufWriteS16(buf, rooms[i]);
		if (rooms[i] < 0) {
			break;
		}
	}
	return buf->error;
}

static inline u32 netbufReadRooms(struct netbuf *buf, s16 *rooms, const s32 num)
{
	for (s32 i = 0; i < num; ++i) {
		rooms[i] = netbufReadS16(buf);
		if (rooms[i] < 0) {
			break;
		}
	}
	return buf->error;
}

static inline u32 netbufWriteGset(struct netbuf *buf, const struct gset *gset)
{
	netbufWriteData(buf, gset, sizeof(*gset));
	return buf->error;
}

static inline u32 netbufReadGset(struct netbuf *buf, struct gset *gset)
{
	netbufReadData(buf, gset, sizeof(*gset));
	return buf->error;
}

// parts of a player move that are only sent when they aren't at rest
#define MOVE_HAS_LEAN   (1 << 0)
#define MOVE_HAS_CROUCH (1 << 1)
#define MOVE_HAS_SPEED  (1 << 2)
#define MOVE_HAS_CROSS  (1 << 3)
#define MOVE_HAS_WEAPON (1 << 4)
// the crosshair's resting place: the middle of the screen (in 1/32 pixels)
#define MOVE_CROSS_X ((SCREEN_WIDTH_LO / 2) * 32)
#define MOVE_CROSS_Y ((SCREEN_HEIGHT_LO / 2) * 32)

static inline s16 netmsgPackS16(f32 v, f32 scale)
{
	v *= scale;
	if (v != v) {
		return 0;
	}
	if (v > 32767.f) {
		return 32767;
	}
	if (v < -32767.f) {
		return -32767;
	}
	return (s16)(v < 0.f ? v - 0.5f : v + 0.5f);
}

// degrees, any range, to a 16-bit turn
static inline u16 netmsgPackAngle(f32 deg)
{
	if (deg != deg) {
		return 0;
	}
	deg = fmodf(deg, 360.f);
	if (deg < 0.f) {
		deg += 360.f;
	}
	return (u16)((u32)(deg * (65536.f / 360.f) + 0.5f) & 0xffff);
}

static inline u32 netbufWritePlayerMove(struct netbuf *buf, const struct netplayermove *in)
{
	// (fixed point where a float's range isn't needed: 37 bytes instead of 53)
	// and the parts that are usually at rest are left out (a bit each in `have`)
	const s16 lean = netmsgPackS16(in->leanofs, 256.f);
	const s16 crouch = netmsgPackS16(in->crouchofs, 64.f);
	const s16 speedf = netmsgPackS16(in->movespeed[0], 2048.f);
	const s16 speeds = netmsgPackS16(in->movespeed[1], 2048.f);
	const s16 crossx = netmsgPackS16(in->crosspos[0], 32.f);
	const s16 crossy = netmsgPackS16(in->crosspos[1], 32.f);
	const u8 have = (lean ? MOVE_HAS_LEAN : 0) | (crouch ? MOVE_HAS_CROUCH : 0)
		| ((speedf || speeds) ? MOVE_HAS_SPEED : 0)
		| ((crossx != MOVE_CROSS_X || crossy != MOVE_CROSS_Y) ? MOVE_HAS_CROSS : 0)
		| (in->weaponnum != -1 ? MOVE_HAS_WEAPON : 0);
	netbufWriteU32(buf, in->tick);
	netbufWriteU32(buf, in->ucmd);
	netbufWriteU8(buf, have);
	if (have & MOVE_HAS_LEAN) {
		netbufWriteS16(buf, lean);
	}
	if (have & MOVE_HAS_CROUCH) {
		netbufWriteS16(buf, crouch);
	}
	if (have & MOVE_HAS_SPEED) {
		netbufWriteS16(buf, speedf);
		netbufWriteS16(buf, speeds);
	}
	netbufWriteU16(buf, netmsgPackAngle(in->angles[0]));
	netbufWriteU16(buf, netmsgPackAngle(in->angles[1]));
	if (have & MOVE_HAS_CROSS) {
		netbufWriteS16(buf, crossx);
		netbufWriteS16(buf, crossy);
	}
	if (have & MOVE_HAS_WEAPON) {
		netbufWriteS8(buf, in->weaponnum);
	}
	netbufWriteCoord(buf, &in->pos);
	if (in->ucmd & UCMD_AIMMODE) {
		netbufWriteF32(buf, in->zoomfov);
	}
	return buf->error;
}

static inline u32 netbufReadPlayerMove(struct netbuf *buf, struct netplayermove *in)
{
	in->tick = netbufReadU32(buf);
	in->ucmd = netbufReadU32(buf);
	const u8 have = netbufReadU8(buf);
	in->leanofs = (have & MOVE_HAS_LEAN) ? (f32)netbufReadS16(buf) / 256.f : 0.f;
	in->crouchofs = (have & MOVE_HAS_CROUCH) ? (f32)netbufReadS16(buf) / 64.f : 0.f;
	in->movespeed[0] = (have & MOVE_HAS_SPEED) ? (f32)netbufReadS16(buf) / 2048.f : 0.f;
	in->movespeed[1] = (have & MOVE_HAS_SPEED) ? (f32)netbufReadS16(buf) / 2048.f : 0.f;
	in->angles[0] = (f32)netbufReadU16(buf) * (360.f / 65536.f);
	in->angles[1] = (f32)netbufReadU16(buf) * (360.f / 65536.f);
	if (in->angles[1] > 180.f) {
		in->angles[1] -= 360.f; // looking up or down: -90..90
	}
	in->crosspos[0] = (f32)((have & MOVE_HAS_CROSS) ? netbufReadS16(buf) : MOVE_CROSS_X) / 32.f;
	in->crosspos[1] = (f32)((have & MOVE_HAS_CROSS) ? netbufReadS16(buf) : MOVE_CROSS_Y) / 32.f;
	in->weaponnum = (have & MOVE_HAS_WEAPON) ? netbufReadS8(buf) : -1;
	netbufReadCoord(buf, &in->pos);
	if (in->ucmd & UCMD_AIMMODE) {
		in->zoomfov = netbufReadF32(buf);
	} else {
		in->zoomfov = 0.f;
	}
	return buf->error;
}

static inline u32 netbufWritePropPtr(struct netbuf *buf, const struct prop *prop)
{
	netbufWriteU32(buf, prop ? prop->syncid : 0);
	return buf->error;
}

static inline struct prop *netbufReadPropPtr(struct netbuf *buf)
{
	const u32 syncid = netbufReadU32(buf);
	if (syncid == 0) {
		return NULL;
	}

	struct prop *prop = netPropBySyncId(syncid);
	if (prop) {
		return prop;
	}

	if (g_NetLocalClient && g_NetLocalClient->state >= CLSTATE_GAME && g_NetCurMsgId != SVC_PROP_DAMAGE) {
		// (between matches the host can still be sending about the last one; and damage to
		// something that already blew up here is normal, each machine flies its own copy)
		sysLogPrintf(LOG_WARNING, "NET: prop with syncid %u does not exist (message 0x%02x)", syncid, g_NetCurMsgId);
	}
	return NULL;
}

static inline s32 propRoomsEqual(const RoomNum *ra, const RoomNum *rb)
{
	for (s32 i = 0; i < 8; ++i) {
		if (ra[i] != rb[i]) {
			return 0;
		}
		if (ra[i] == -1) {
			break;
		}
	}
	return 1;
}

/* client -> server */

u32 netmsgClcAuthWrite(struct netbuf *dst)
{
	const char *modDir = fsGetModDir();
	if (!modDir) {
		modDir = "";
	}

	netbufWriteU8(dst, CLC_AUTH);
	netbufWriteStr(dst, g_NetLocalClient->settings.name);
	netbufWriteStr(dst, g_RomName); // TODO: use a CRC or something
	netbufWriteStr(dst, modDir);
	netbufWriteU8(dst, 1); // TODO: number of local players

	return dst->error;
}

u32 netmsgClcAuthRead(struct netbuf *src, struct netclient *srccl)
{
	if (srccl->state != CLSTATE_AUTH) {
		sysLogPrintf(LOG_WARNING, "NET: CLC_AUTH from client %u, who is not in CLSTATE_AUTH", srccl->id);
		return 1;
	}

	char *name = netbufReadStr(src);
	const char *romName = netbufReadStr(src);
	const char *modDir = netbufReadStr(src);
	const u8 players = netbufReadU8(src);

	if (src->error) {
		sysLogPrintf(LOG_WARNING, "NET: malformed CLC_AUTH from client %u", srccl->id);
		netServerKick(srccl, DISCONNECT_KICKED);
		return 1;
	}

	if (strcasecmp(romName, g_RomName) != 0) {
		sysLogPrintf(LOG_WARNING, "NET: CLC_AUTH: client %u has the wrong ROM, disconnecting", srccl->id);
		netServerKick(srccl, DISCONNECT_FILES);
		return src->error;
	}

	if (modDir[0] == '\0') {
		modDir = NULL;
	}

	const char *myModDir = fsGetModDir();
	if ((!myModDir != !modDir) || (myModDir && modDir && strcasecmp(modDir, myModDir) != 0)) {
		sysLogPrintf(LOG_WARNING, "NET: CLC_AUTH: client %u has the wrong mod, disconnecting", srccl->id);
		netServerKick(srccl, DISCONNECT_FILES);
		return src->error;
	}

	// for now use settings from our own client, remote is supposed to send CLC_SETTINGS after CLC_AUTH
	srccl->settings = g_NetLocalClient->settings;
	strncpy(srccl->settings.name, name, sizeof(srccl->settings.name) - 1);
	srccl->state = CLSTATE_LOBBY;

	sysLogPrintf(LOG_NOTE, "NET: CLC_AUTH from client %u (%s), responding", srccl->id, srccl->settings.name);

	netbufStartWrite(&srccl->out);
	netmsgSvcAuthWrite(&srccl->out, srccl);
	netSend(srccl, NULL, true, NETCHAN_CONTROL);

	sysLogPrintf(LOG_NOTE, "NET: %s (%u) joined", srccl->settings.name, srccl->id);

	if (g_NetLocalClient->state >= CLSTATE_GAME) {
		if (g_NetServerJoinInProgress && (g_Vars.normmplayerisrunning || g_Vars.coopplayernum >= 0 || g_Vars.antiplayernum >= 0)) {
			// gets a spare player slot if there is one (netjoin.c)
			netChatPrintf(NULL, "%s connected", name);
			netjoinServerRequest(srccl);
		} else {
			netChatPrintf(NULL, "%s joined and will play from the next match", name);
		}
	} else {
		netChatPrintf(NULL, "%s joined", name);
	}

	return 0;
}

u32 netmsgClcChatWrite(struct netbuf *dst, const char *str)
{
	netbufWriteU8(dst, CLC_CHAT);
	netbufWriteStr(dst, str);
	return dst->error;
}

u32 netmsgClcChatRead(struct netbuf *src, struct netclient *srccl)
{
	char tmp[1024];
	const char *msg = netbufReadStr(src);
	if (msg && !src->error) {
		sysLogPrintf(LOG_CHAT & ~LOGFLAG_SHOWMSG, "%s", msg);
		nethudChatAdd(msg);
		netbufStartWrite(&g_NetMsgRel);
		netmsgSvcChatWrite(&g_NetMsgRel, msg);
		netSend(NULL, &g_NetMsgRel, true, NETCHAN_CONTROL); // control channel, so players waiting in the lobby see it too
	}
	return src->error;
}

u32 netmsgClcMoveWrite(struct netbuf *dst)
{
	netbufWriteU8(dst, CLC_MOVE);
	netbufWriteU32(dst, g_NetLocalClient->inmove[0].tick);
	netbufWritePlayerMove(dst, &g_NetLocalClient->outmove[0]);
	// what we are looking at: the newest server time we can know of, and how far behind it
	// guards and simulants are drawn (for lag compensation)
	netbufWriteF32(dst, netchrClientNewestTime());
	const f32 chrdelay = netchrClientDisplayDelay() * 8.f;
	netbufWriteU8(dst, chrdelay > 255.f ? 255 : (u8)chrdelay);
	netbufWriteU8(dst, netchrClientLoss());
	// when this position was true on our clock (for showing us smoothly on the host), and how
	// far behind we show the other players (for lag compensation)
	netbufWriteF32(dst, netchrClock());
	f32 pldelay = 0.f;
	s32 numsmooth = 0;
	for (s32 i = 0; i < NET_MAX_CLIENTS; ++i) {
		const struct netclient *ocl = &g_NetClients[i];
		if (ocl != g_NetLocalClient && ocl->state >= CLSTATE_GAME && ocl->player && !ocl->player->isdead) {
			const f32 d = netsmoothDelay(&ocl->smooth);
			if (d > 0.f) {
				pldelay += d;
				++numsmooth;
			}
		}
	}
	pldelay = numsmooth ? pldelay / (f32)numsmooth * 8.f : 0.f;
	netbufWriteU8(dst, pldelay > 255.f ? 255 : (u8)pldelay);
	return dst->error;
}

u32 netmsgClcMoveRead(struct netbuf *src, struct netclient *srccl)
{
	struct netplayermove newmove;
	const u32 outmoveack = netbufReadU32(src);
	netbufReadPlayerMove(src, &newmove);
	const f32 viewtime = netbufReadF32(src);
	const u8 chrdelay = netbufReadU8(src);
	const u8 loss = netbufReadU8(src);
	const f32 sendtime = netbufReadF32(src);
	const u8 pldelay = netbufReadU8(src);

	if (srccl->state != CLSTATE_GAME) {
		// silently ignore
		return src->error;
	}

	srccl->outmoveack = outmoveack;

	// someone who joined mid-match has finished loading
	netjoinServerOnMove(srccl);

	if (!src->error) {
		netlagOnClientMove(srccl, viewtime, (f32)chrdelay / 8.f);
		srccl->loss = loss > 100 ? 100 : loss;
		srccl->pldelay = (f32)pldelay / 8.f;
	}

	if (!src->error) {
		// enforce teleports and such
		if (srccl->forcetick && srccl->player) {
			if (srccl->outmoveack >= srccl->forcetick) {
				// client has acknowledged our last sent move, clear the force flags
				srccl->forcetick = 0;
				srccl->player->ucmd &= ~UCMD_FL_FORCEMASK;
				sysLogPrintf(LOG_NOTE, "NET: client %u successfully forcemoved", srccl->id);
			} else {
				// client hasn't teleported yet, discard the new position from the input command
				if (srccl->player->ucmd & UCMD_FL_FORCEPOS) {
					newmove.pos = srccl->player->prop->pos;
				}
				if (srccl->player->ucmd & UCMD_FL_FORCEANGLE) {
					newmove.angles[0] = srccl->player->vv_theta;
					newmove.angles[1] = srccl->player->vv_verta;
				}
			}
		}
		// a jump starts on the move where the bit turns on; catch it here, per packet, since
		// several moves can arrive in one frame and only the last two are kept
		if ((newmove.ucmd & UCMD_JUMP) && !(srccl->inmove[0].ucmd & UCMD_JUMP)) {
			srccl->jumppending = 1;
		}
		// make space in the move stack
		memmove(srccl->inmove + 1, srccl->inmove, sizeof(srccl->inmove) - sizeof(*srccl->inmove));
		srccl->inmove[0] = newmove;
		srccl->lerpticks = 0;
		netsmoothAdd(&srccl->smooth, sendtime, &newmove.pos);
	}

	return src->error;
}

u32 netmsgClcSettingsWrite(struct netbuf *dst)
{
	netbufWriteU8(dst, CLC_SETTINGS);
	netbufWriteU16(dst, g_NetLocalClient->settings.options);
	netbufWriteU8(dst, g_NetLocalClient->settings.bodynum);
	netbufWriteU8(dst, g_NetLocalClient->settings.headnum);
	netbufWriteF32(dst, g_NetLocalClient->settings.fovy);
	netbufWriteF32(dst, g_NetLocalClient->settings.fovzoommult);
	netbufWriteStr(dst, g_NetLocalClient->settings.name);
	netbufWriteU8(dst, g_NetLocalClient->settings.autoequip);
	return dst->error;
}

u32 netmsgClcSettingsRead(struct netbuf *src, struct netclient *srccl)
{
	const u16 options = netbufReadU16(src);
	const u8 bodynum = netbufReadU8(src);
	const u8 headnum = netbufReadU8(src);
	const f32 fovy = netbufReadF32(src);
	const f32 fovzoommult = netbufReadF32(src);
	char *name = netbufReadStr(src);
	const u8 autoequip = netbufReadU8(src);

	if (src->error) {
		sysLogPrintf(LOG_WARNING, "NET: malformed CLC_SETTINGS from client %u", srccl->id);
		netServerKick(srccl, DISCONNECT_KICKED);
		return 1;
	}

	if (srccl->settings.name[0] && strncmp(srccl->settings.name, name, MAX_PLAYERNAME) != 0) {
		netChatPrintf(NULL, "%s is now known as %s", srccl->settings.name, name);
	}

	strncpy(srccl->settings.name, name, sizeof(srccl->settings.name) - 1);
	srccl->settings.options = options;
	srccl->settings.bodynum = bodynum;
	srccl->settings.headnum = headnum;
	srccl->settings.fovy = fovy;
	srccl->settings.fovzoommult = fovzoommult;
	srccl->settings.autoequip = autoequip;

	return src->error;
}

/* server -> client */

u32 netmsgSvcAuthWrite(struct netbuf *dst, struct netclient *authcl)
{
	netbufWriteU8(dst, SVC_AUTH);
	netbufWriteU8(dst, authcl - g_NetClients);
	netbufWriteU8(dst, g_NetMaxClients);
	netbufWriteU32(dst, g_NetTick);
	netbufWriteU8(dst, g_NetLocalClient->state >= CLSTATE_GAME); // match in progress
	return dst->error;
}

u32 netmsgSvcAuthRead(struct netbuf *src, struct netclient *srccl)
{
	if (g_NetLocalClient->state != CLSTATE_AUTH) {
		sysLogPrintf(LOG_WARNING, "NET: SVC_AUTH from server but we're not in AUTH state");
		return 1;
	}

	const u8 id = netbufReadU8(src);
	const u8 maxclients = netbufReadU8(src);
	g_NetTick = netbufReadU32(src);
	g_NetJoinedMidMatch = netbufReadU8(src);
	if (g_NetLocalClient->in.error || id == NET_NULL_CLIENT || id == 0 || maxclients == 0) {
		sysLogPrintf(LOG_WARNING, "NET: malformed SVC_AUTH from server");
		return 1;
	}

	sysLogPrintf(LOG_NOTE, "NET: SVC_AUTH from server, our ID is %u%s", id,
		g_NetJoinedMidMatch ? " (match in progress, waiting for the next one)" : "");

	// there's at least one client, which is us, and we know maxclients as well
	g_NetMaxClients = maxclients;
	g_NetNumClients = 1;

	// we now know our proper ID, so move to the appropriate client slot and reset the old one
	g_NetLocalClient = &g_NetClients[id];
	g_NetClients[id] = g_NetClients[NET_MAX_CLIENTS];
	g_NetLocalClient->out.data = g_NetLocalClient->out_data;
	g_NetLocalClient->id = id;

	// clear out the old slot
	g_NetClients[NET_MAX_CLIENTS].id = NET_MAX_CLIENTS;
	g_NetClients[NET_MAX_CLIENTS].state = 0;
	g_NetClients[NET_MAX_CLIENTS].peer = NULL;

	// the server's client probably is in the lobby state by now
	g_NetClients[0].state = CLSTATE_LOBBY;

	g_NetLocalClient->state = CLSTATE_LOBBY;

	return src->error;
}

u32 netmsgSvcChatWrite(struct netbuf *dst, const char *str)
{
	netbufWriteU8(dst, SVC_CHAT);
	netbufWriteStr(dst, str);
	return dst->error;
}

u32 netmsgSvcChatRead(struct netbuf *src, struct netclient *srccl)
{
	char tmp[1024];
	const char *msg = netbufReadStr(src);
	if (msg && !src->error) {
		// (shown by the chat overlay rather than as a console message)
		sysLogPrintf(LOG_CHAT & ~LOGFLAG_SHOWMSG, "%s", msg);
		nethudChatAdd(msg);
	}
	return src->error;
}

static u32 netmsgSvcStageStartWriteImpl(struct netbuf *dst, const bool join)
{
	netbufWriteU8(dst, SVC_STAGE_START);

	netbufWriteU32(dst, g_NetTick);

	if (join) {
		// someone joining mid-match loads the stage as it was at the start
		u64 seed1, seed2;
		netjoinGetSeeds(&seed1, &seed2);
		netbufWriteU64(dst, seed1);
		netbufWriteU64(dst, seed2);
	} else {
		netjoinSaveSeeds();
		netbufWriteU64(dst, g_RngSeed);
		netbufWriteU64(dst, g_Rng2Seed);
	}

	netbufWriteU8(dst, g_StageNum);

	if (g_StageNum == STAGE_TITLE || g_StageNum == STAGE_CITRAINING) {
		// going back to lobby, don't need anything else
		return dst->error;
	}

	// game mode
	const u8 mode = (g_Vars.antiplayernum >= 0) ? NETGAMEMODE_ANTI
		: (g_Vars.coopplayernum >= 0) ? NETGAMEMODE_COOP : NETGAMEMODE_COMBAT;
	netbufWriteU8(dst, mode);

	// the host's cheats apply to everyone
	netbufWriteU32(dst, g_CheatsEnabledBank0);
	netbufWriteU32(dst, g_CheatsEnabledBank1);

	// and so does its auto respawn delay
	netbufWriteU8(dst, (u8)g_MpAutoRespawnSecs);

	if (mode == NETGAMEMODE_COOP || mode == NETGAMEMODE_ANTI) {
		netbufWriteU8(dst, g_MissionConfig.stagenum);
		netbufWriteU8(dst, g_MissionConfig.stageindex);
		netbufWriteU8(dst, g_MissionConfig.difficulty);
		netbufWriteU8(dst, g_MissionConfig.pdmode);
		netbufWriteU8(dst, g_MissionConfig.pdmodereaction);
		netbufWriteU8(dst, g_MissionConfig.pdmodehealth);
		netbufWriteU8(dst, g_MissionConfig.pdmodedamage);
		netbufWriteU8(dst, g_MissionConfig.pdmodeaccuracy);
		netbufWriteF32(dst, g_MissionConfig.pdmodereactionf);
		netbufWriteF32(dst, g_MissionConfig.pdmodehealthf);
		netbufWriteF32(dst, g_MissionConfig.pdmodedamagef);
		netbufWriteF32(dst, g_MissionConfig.pdmodeaccuracyf);
		netbufWriteU8(dst, g_Vars.coopradaron);
		netbufWriteU8(dst, g_Vars.coopfriendlyfire);
		netbufWriteU8(dst, g_Vars.antiradaron);
		netbufWriteU8(dst, PLAYERCOUNT());
	}

	// combat sim settings (sent in every mode, chrslots matters for co-op too)
	netbufWriteU8(dst, g_MpSetup.scenario);
	netbufWriteU8(dst, g_MpSetup.scorelimit);
	netbufWriteU8(dst, g_MpSetup.timelimit);
	netbufWriteU16(dst, g_MpSetup.teamscorelimit);
	netbufWriteU16(dst, g_MpSetup.chrslots);
	netbufWriteU32(dst, g_MpSetup.options);
	netbufWriteData(dst, g_MpSetup.weapons, sizeof(g_MpSetup.weapons));

	// simulants; their slots are in the high bits of chrslots
	for (s32 i = 0; i < MAX_BOTS; ++i) {
		if (g_MpSetup.chrslots & (1 << (i + MAX_PLAYERS))) {
			const struct mpbotconfig *bot = &g_BotConfigsArray[i];
			netbufWriteU8(dst, bot->type);
			netbufWriteU8(dst, bot->difficulty);
			netbufWriteU8(dst, bot->base.mpheadnum);
			netbufWriteU8(dst, bot->base.mpbodynum);
			netbufWriteU8(dst, bot->base.team);
			netbufWriteStr(dst, bot->base.name);
		}
	}

	// who the fuck is in the game: everyone past auth (g_NetNumClients also counts peers that
	// are still connecting or were turned away, and those have no player config yet)
	// (for a mid-match join: everyone who is in the match, with the body their slot was
	// loaded with on the other machines)
	const u32 minstate = join ? CLSTATE_GAME : CLSTATE_LOBBY;
	u8 numingame = 0;
	for (s32 i = 0; i < g_NetMaxClients; ++i) {
		if (g_NetClients[i].state >= minstate && g_NetClients[i].config) {
			++numingame;
		}
	}
	netbufWriteU8(dst, numingame);
	for (s32 i = 0; i < g_NetMaxClients; ++i) {
		struct netclient *ncl = &g_NetClients[i];
		if (ncl->state >= minstate && ncl->config) {
			ncl->settings.team = ncl->config->base.team;
			netbufWriteU8(dst, ncl->id);
			netbufWriteU8(dst, ncl->playernum);
			netbufWriteU8(dst, ncl->settings.team);
			netbufWriteU16(dst, ncl->settings.options);
			netbufWriteU8(dst, join ? ncl->config->base.mpbodynum : ncl->settings.bodynum);
			netbufWriteU8(dst, join ? ncl->config->base.mpheadnum : ncl->settings.headnum);
			netbufWriteF32(dst, ncl->settings.fovy);
			netbufWriteF32(dst, ncl->settings.fovzoommult);
			netbufWriteStr(dst, ncl->settings.name);
			if (!join) {
				memset(ncl->inmove, 0, sizeof(ncl->inmove));
				memset(ncl->outmove, 0, sizeof(ncl->outmove));
				ncl->lerpticks = 0;
				ncl->outmoveack = 0;
				ncl->joinpending = 0;
				ncl->state = CLSTATE_GAME;
			}
		}
	}

	// player slots nobody owns, and the match clock for a mid-match join
	netjoinStageStartWrite(dst, join);

	return dst->error;
}

u32 netmsgSvcStageStartWrite(struct netbuf *dst)
{
	return netmsgSvcStageStartWriteImpl(dst, false);
}

u32 netmsgSvcStageStartWriteJoin(struct netbuf *dst)
{
	return netmsgSvcStageStartWriteImpl(dst, true);
}

u32 netmsgSvcStageStartRead(struct netbuf *src, struct netclient *srccl)
{
	if (srccl->state != CLSTATE_LOBBY) {
		sysLogPrintf(LOG_WARNING, "NET: SVC_STAGE from server but we're not in LOBBY state");
		return 1;
	}

	g_NetTick = netbufReadU32(src);

	g_NetRngSeeds[0] = netbufReadU64(src);
	g_NetRngSeeds[1] = netbufReadU64(src);
	g_NetRngLatch = true;
	g_NetJoinedMidMatch = false;

	const u8 stagenum = netbufReadU8(src);

	if (stagenum == STAGE_TITLE || stagenum == STAGE_CITRAINING) {
		// server went back to lobby, we don't really care
		return src->error;
	}

	const u8 mode = netbufReadU8(src);
	u8 missionplayers = 0;

	g_CheatsEnabledBank0 = netbufReadU32(src);
	g_CheatsEnabledBank1 = netbufReadU32(src);
	g_NetHostRespawnSecs = netbufReadU8(src);
	if (g_CheatsEnabledBank0 || g_CheatsEnabledBank1) {
		sysLogPrintf(LOG_NOTE, "NET: host cheats %08x %08x", g_CheatsEnabledBank0, g_CheatsEnabledBank1);
	}

	if (mode == NETGAMEMODE_COOP || mode == NETGAMEMODE_ANTI) {
		g_MissionConfig.iscoop = (mode == NETGAMEMODE_COOP);
		g_MissionConfig.isanti = (mode == NETGAMEMODE_ANTI);
		g_MissionConfig.stagenum = netbufReadU8(src);
		g_MissionConfig.stageindex = netbufReadU8(src);
		g_MissionConfig.difficulty = netbufReadU8(src);
		g_MissionConfig.pdmode = netbufReadU8(src);
		g_MissionConfig.pdmodereaction = netbufReadU8(src);
		g_MissionConfig.pdmodehealth = netbufReadU8(src);
		g_MissionConfig.pdmodedamage = netbufReadU8(src);
		g_MissionConfig.pdmodeaccuracy = netbufReadU8(src);
		g_MissionConfig.pdmodereactionf = netbufReadF32(src);
		g_MissionConfig.pdmodehealthf = netbufReadF32(src);
		g_MissionConfig.pdmodedamagef = netbufReadF32(src);
		g_MissionConfig.pdmodeaccuracyf = netbufReadF32(src);
		g_Vars.coopradaron = netbufReadU8(src);
		g_Vars.coopfriendlyfire = netbufReadU8(src);
		g_Vars.antiradaron = netbufReadU8(src);
		missionplayers = netbufReadU8(src);
	} else if (mode != NETGAMEMODE_COMBAT) {
		sysLogPrintf(LOG_WARNING, "NET: SVC_STAGE: unsupported game mode %u", mode);
		return 1;
	}

	g_MpSetup.stagenum = stagenum;
	g_MpSetup.scenario = netbufReadU8(src);
	g_MpSetup.scorelimit = netbufReadU8(src);
	g_MpSetup.timelimit = netbufReadU8(src);
	g_MpSetup.teamscorelimit = netbufReadU16(src);
	g_MpSetup.chrslots = netbufReadU16(src);
	g_MpSetup.options = netbufReadU32(src);
	netbufReadData(src, g_MpSetup.weapons, sizeof(g_MpSetup.weapons));
	strcpy(g_MpSetup.name, "server");

	// simulants
	for (s32 i = 0; i < MAX_BOTS; ++i) {
		if (g_MpSetup.chrslots & (1 << (i + MAX_PLAYERS))) {
			struct mpbotconfig *bot = &g_BotConfigsArray[i];
			bot->type = netbufReadU8(src);
			bot->difficulty = netbufReadU8(src);
			bot->base.mpheadnum = netbufReadU8(src);
			bot->base.mpbodynum = netbufReadU8(src);
			bot->base.team = netbufReadU8(src);
			const char *name = netbufReadStr(src);
			if (name) {
				strncpy(bot->base.name, name, sizeof(bot->base.name) - 1);
				bot->base.name[sizeof(bot->base.name) - 1] = '\0';
			}
		}
	}

	if (src->error) {
		sysLogPrintf(LOG_WARNING, "NET: malformed SVC_STAGE from server");
		return 1;
	}

	// read players
	const u8 numplayers = netbufReadU8(src);
	if (src->error || !numplayers || numplayers > g_NetMaxClients + 1) {
		sysLogPrintf(LOG_WARNING, "NET: malformed SVC_STAGE from server");
		return 2;
	}

	for (u8 i = 0; i < numplayers; ++i) {
		const u8 id = netbufReadU8(src);
		struct netclient *ncl = &g_NetClients[id];
		ncl->playernum = netbufReadU8(src);
		ncl->settings.team = netbufReadU8(src);
		if (ncl == g_NetLocalClient) {
			netjoinSetMySvNum(ncl->playernum);
		}
		if (ncl != g_NetLocalClient) {
			ncl->id = id;
			ncl->settings.options = netbufReadU16(src);
			ncl->settings.bodynum = netbufReadU8(src);
			ncl->settings.headnum = netbufReadU8(src);
			ncl->settings.fovy = netbufReadF32(src);
			ncl->settings.fovzoommult = netbufReadF32(src);
			char *name = netbufReadStr(src);
			if (name) {
				strncpy(ncl->settings.name, name, sizeof(ncl->settings.name) - 1);
			} else {
				sysLogPrintf(LOG_WARNING, "NET: malformed SVC_STAGE from server");
				return 3;
			}
		} else {
			// skip our own settings except for the team and player number
			netbufReadU16(src);
			netbufReadU8(src);
			netbufReadU8(src);
			netbufReadF32(src);
			netbufReadF32(src);
			netbufReadStr(src);
		}
		ncl->state = CLSTATE_GAME;
		ncl->player = NULL;
	}

	netjoinStageStartRead(src);

	if (src->error) {
		return src->error;
	}

	// set teams on the player configs, but swap teams with the server player
	// because we haven't swapped player numbers yet (see netPlayersAlloc)
	for (u32 i = 0; i < NET_MAX_CLIENTS; ++i) {
		struct netclient *ncl = &g_NetClients[i];
		if (ncl->state) {
			u32 playernum = 0;
			if (ncl->id == 0) {
				playernum = g_NetLocalClient->playernum;
			} else if (ncl == g_NetLocalClient) {
				playernum = g_NetClients[0].playernum;
			} else {
				playernum = ncl->playernum;
			}
			g_PlayerConfigsArray[playernum].base.team = ncl->settings.team;
		}
	}

	g_NetNumClients = numplayers;

	sysLogPrintf(LOG_NOTE, "NET: SVC_STAGE from server: going to stage 0x%02x with %u players (mode %u)", g_MpSetup.stagenum, numplayers, mode);

	if (mode == NETGAMEMODE_COOP || mode == NETGAMEMODE_ANTI) {
		// the host is Bond; we're a co-op buddy, or one of the counter-operatives. Our local
		// player is always index 0 and the host takes our server-side slot (see netPlayersAllocate)
		g_Vars.numaibuddies = 0;
		g_Vars.bondplayernum = g_NetLocalClient->playernum;
		g_Vars.coopplayernum = (mode == NETGAMEMODE_COOP) ? 0 : -1;
		g_Vars.antiplayernum = (mode == NETGAMEMODE_ANTI) ? 0 : -1;
		g_Vars.antiheadnum = -1;
		g_Vars.antibodynum = -1;
		// (there can be slots nobody owns yet, for people who join during the mission)
		setNumPlayers((missionplayers >= numplayers && missionplayers <= MAX_PLAYERS) ? missionplayers : numplayers);
		lvSetDifficulty(g_MissionConfig.difficulty);
		titleSetNextStage(g_MissionConfig.stagenum);
		titleSetNextMode(TITLEMODE_SKIP);
		mainChangeToStage(g_MissionConfig.stagenum);
	} else {
		mpStartMatch();
	}

	menuStop();

	return 0;
}

u32 netmsgSvcStageEndWrite(struct netbuf *dst)
{
	netbufWriteU8(dst, SVC_STAGE_END);

	// who aborted the mission (only the host can, but keep it general)
	u8 abortedmask = 0;
	for (s32 i = 0; i < g_NetMaxClients && i < 8; ++i) {
		struct netclient *ncl = &g_NetClients[i];
		if (ncl->state && ncl->player && ncl->player->aborted) {
			abortedmask |= 1 << i;
		}
	}
	netbufWriteU8(dst, (g_Vars.antiplayernum >= 0) ? NETGAMEMODE_ANTI : (g_Vars.coopplayernum >= 0) ? NETGAMEMODE_COOP : NETGAMEMODE_COMBAT);
	netbufWriteU8(dst, abortedmask);

	for (s32 i = 0; i < g_NetMaxClients; ++i) {
		struct netclient *ncl = &g_NetClients[i];
		if (ncl->state) {
			ncl->state = CLSTATE_LOBBY;
			ncl->playernum = 0;
			if (ncl->player) {
				ncl->player->client = NULL;
				ncl->player->isremote = false;
				ncl->player = NULL;
			}
			if (ncl->config) {
				ncl->config->client = NULL;
				ncl->config = NULL;
			}
		}
	}

	return dst->error;
}

u32 netmsgSvcStageEndRead(struct netbuf *src, struct netclient *srccl)
{
	const u8 mode = netbufReadU8(src);
	const u8 abortedmask = netbufReadU8(src);

	if (src->error) {
		return src->error;
	}

	if (g_NetLocalClient->state != CLSTATE_GAME) {
		// we joined while this match was running and sat it out in the lobby
		sysLogPrintf(LOG_NOTE, "NET: SVC_STAGE_END for a match we weren't in, the next one includes us");
		g_NetJoinedMidMatch = false;
		return src->error;
	}

	// the end screen looks at these, so set them before the players go away
	for (s32 i = 0; i < g_NetMaxClients && i < 8; ++i) {
		struct netclient *ncl = &g_NetClients[i];
		if ((abortedmask & (1 << i)) && ncl->player) {
			ncl->player->aborted = true;
		}
	}

	sysLogPrintf(LOG_NOTE, "NET: SVC_STAGE_END from server (mode %u, aborted 0x%02x)", mode, abortedmask);

	for (s32 i = 0; i < g_NetMaxClients; ++i) {
		struct netclient *ncl = &g_NetClients[i];
		if (ncl->state) {
			ncl->state = CLSTATE_DISCONNECTED;
			ncl->player = NULL;
			ncl->config = NULL;
		}
	}

	g_NetLocalClient->state = CLSTATE_LOBBY;

	g_NumReasonsToEndMpMatch = 1;
	mainEndStage();

	return src->error;
}

u32 netmsgSvcPlayerMoveWrite(struct netbuf *dst, struct netclient *movecl)
{
	if (movecl->state < CLSTATE_GAME || !movecl->player || !movecl->player->prop) {
		return dst->error;
	}

	netbufWriteU8(dst, SVC_PLAYER_MOVE);
	netbufWriteU8(dst, movecl->id);
	netbufWriteU32(dst, movecl->inmove[0].tick);
	netbufWritePlayerMove(dst, &movecl->outmove[0]);
	netbufWriteF32(dst, netchrClock()); // when that was, for showing them smoothly
	if (movecl->outmove[0].ucmd & UCMD_FL_FORCEMASK) {
		netbufWriteRooms(dst, movecl->player->prop->rooms, ARRAYCOUNT(movecl->player->prop->rooms));
	}

	return dst->error;
}

u32 netmsgSvcPlayerMoveRead(struct netbuf *src, struct netclient *srccl)
{
	u8 id = 0;
	u32 outmoveack = 0;
	struct netplayermove newmove;
	RoomNum newrooms[8] = { -1 };

	id = netbufReadU8(src);
	outmoveack = netbufReadU32(src);
	netbufReadPlayerMove(src, &newmove);
	const f32 srvtime = netbufReadF32(src);
	if (newmove.ucmd & UCMD_FL_FORCEMASK) {
		netbufReadRooms(src, newrooms, ARRAYCOUNT(newrooms));
	}

	if (src->error || srccl->state < CLSTATE_GAME) {
		return src->error;
	}

	struct netclient *movecl = &g_NetClients[id];

	// make space in the move stack
	memmove(movecl->inmove + 1, movecl->inmove, sizeof(movecl->inmove) - sizeof(*movecl->inmove));
	movecl->inmove[0] = newmove;
	movecl->outmoveack = outmoveack;
	movecl->lerpticks = 0;
	if (movecl != g_NetLocalClient) {
		netsmoothAdd(&movecl->smooth, srvtime, &newmove.pos);
	}

	if (movecl == g_NetLocalClient && (newmove.ucmd & UCMD_FL_FORCEMASK)) {
		// server wants to teleport us
		if (movecl->player && movecl->player->prop) {
			chrSetPos(movecl->player->prop->chr, &newmove.pos, newrooms, newmove.angles[0], (newmove.ucmd & UCMD_FL_FORCEGROUND) != 0);
		}
	}

	return src->error;
}

u32 netmsgSvcPlayerStatsWrite(struct netbuf *dst, struct netclient *actcl)
{
	if (actcl->state < CLSTATE_GAME || !actcl->player || !actcl->player->prop) {
		return dst->error;
	}
	const struct player *pl = actcl->player;
	const u8 flags = (pl->isdead != 0) | (pl->gunctrl.dualwielding << 1) |
		(pl->hands[0].inuse << 2) | (pl->hands[1].inuse << 3);
	netbufWriteU8(dst, SVC_PLAYER_STATS);
	netbufWriteU8(dst, actcl->id);
	netbufWriteU8(dst, flags);
	netbufWriteS8(dst, pl->gunctrl.weaponnum);
	netbufWriteF32(dst, pl->prop->chr->damage);
	netbufWriteF32(dst, pl->bondhealth);
	netbufWriteF32(dst, pl->prop->chr->cshield);
	netbufWriteCoord(dst, &pl->bondshotspeed);

	for (s32 i = 0; i < 2; ++i) {
		if (pl->hands[i].inuse) {
			netbufWriteS16(dst, pl->hands[i].loadedammo[0]);
			netbufWriteS16(dst, pl->hands[i].loadedammo[1]);
		}
	}

	// assemble a bitmask of all non-zero ammo entries below 32
	u32 mask = 0;
	for (u32 i = 0; i < 32; ++i) {
		if (pl->ammoheldarr[i]) {
			mask |= (1 << i);
		}
	}

	netbufWriteU32(dst, mask);

	// write all entries that are non-zero or have index above 32
	for (s32 i = 0; i < ARRAYCOUNT(pl->ammoheldarr); ++i) {
		if (pl->ammoheldarr[i] || i >= 32) {
			netbufWriteS16(dst, pl->ammoheldarr[i]);
		}
	}

	return dst->error;
}

u32 netmsgSvcPlayerStatsRead(struct netbuf *src, struct netclient *srccl)
{
	const u8 clid = netbufReadU8(src);
	const u8 flags = netbufReadU8(src);
	const s8 newweaponnum = netbufReadS8(src);
	const f32 newdamage = netbufReadF32(src);
	const f32 newhealth = netbufReadF32(src);
	const f32 newshield = netbufReadF32(src);
	struct coord newshotspeed; netbufReadCoord(src, &newshotspeed);
	const bool handused[2] = { (flags & (1 << 2)) != 0, (flags & (1 << 3)) != 0 };

	// (read the whole message before any early return)
	s16 newloaded[2][2] = { { 0, 0 }, { 0, 0 } };
	for (s32 i = 0; i < 2; ++i) {
		if (handused[i]) {
			newloaded[i][0] = netbufReadS16(src);
			newloaded[i][1] = netbufReadS16(src);
		}
	}
	const u32 ammomask = netbufReadU32(src);
	s16 newammo[ARRAYCOUNT(((struct player *)0)->ammoheldarr)];
	for (s32 i = 0; i < ARRAYCOUNT(newammo); ++i) {
		newammo[i] = (i >= 32 || (ammomask & (1 << i))) ? netbufReadS16(src) : 0;
	}

	if (src->error) {
		return src->error;
	}

	struct netclient *actcl = g_NetClients + clid;
	if (actcl->state < CLSTATE_GAME) {
		return 1;
	}

	struct player *pl = actcl->player;
	if (!pl || !pl->prop) {
		return src->error;
	}

	pl->prop->chr->damage = newdamage;
	pl->prop->chr->cshield = newshield;
	pl->bondhealth = newhealth;
	pl->bondshotspeed = newshotspeed;

	for (s32 i = 0; i < 2; ++i) {
		if (handused[i]) {
			pl->hands[i].loadedammo[0] = newloaded[i][0];
			pl->hands[i].loadedammo[1] = newloaded[i][1];
		}
	}

	for (s32 i = 0; i < ARRAYCOUNT(pl->ammoheldarr); ++i) {
		pl->ammoheldarr[i] = newammo[i];
	}

	const s32 prevplayernum = g_Vars.currentplayernum;
	setCurrentPlayerNum(actcl->playernum);

	bool newisdead = (flags & (1 << 0)) != 0;
	if (actcl == g_NetLocalClient && netjoinClientAwaitingSpawn(newisdead)) {
		// just joined mid-match: our slot's player is still down on the host until it
		// lets us in. Don't show that as a death.
		newisdead = pl->isdead;
	}
	if (!pl->isdead && newisdead) {
		s16 shooter;
		if (pl->prop->chr->lastshooter >= 0 && pl->prop->chr->timeshooter > 0) {
			shooter = pl->prop->chr->lastshooter;
		} else {
			shooter = g_Vars.currentplayernum;
		}
		playerDieByShooter(shooter, true);
	} else if (pl->isdead && !newisdead) {
		playerStartNewLife();
	}

	const bool dualwielding = (flags & (1 << 1)) != 0;
	if (!pl->isdead && (newweaponnum != pl->gunctrl.weaponnum || dualwielding != pl->gunctrl.dualwielding)) {
		if (pl->isremote && newweaponnum > WEAPON_UNARMED && !invHasSingleWeaponIncAllGuns(newweaponnum)) {
			// we never saw them pick it up (we joined later)
			invGiveSingleWeapon(newweaponnum);
		}
		pl->gunctrl.dualwielding = dualwielding;
		bgunEquipWeapon(newweaponnum);
	}

	setCurrentPlayerNum(prevplayernum);

	return src->error;
}

u32 netmsgSvcPropMoveWrite(struct netbuf *dst, struct prop *prop, struct coord *initrot)
{
	u8 flags = (prop->obj != NULL);

	struct projectile *projectile = NULL;
	if (prop->obj) {
		if (prop->obj->hidden & OBJHFLAG_EMBEDDED) {
			projectile = prop->obj->embedment->projectile;
		} else if (prop->obj->hidden & OBJHFLAG_PROJECTILE) {
			projectile = prop->obj->projectile;
		}
		if (projectile) {
			flags |= (1 << 1);
			if (initrot) {
				flags |= (1 << 2);
			}
			if (prop->obj->type == OBJTYPE_HOVERPROP || prop->obj->type == OBJTYPE_HOVERBIKE) {
				flags |= (1 << 3);
			}
		}
	}

	netbufWriteU8(dst, SVC_PROP_MOVE);
	netbufWriteU8(dst, flags);
	netbufWritePropPtr(dst, prop);
	netbufWriteCoord(dst, &prop->pos);
	netbufWriteRooms(dst, prop->rooms, ARRAYCOUNT(prop->rooms));
	if (projectile) {
		netbufWriteCoord(dst, &projectile->speed);
		netbufWriteF32(dst, projectile->unk0dc);
		netbufWriteU32(dst, projectile->flags);
		netbufWriteS8(dst, projectile->bouncecount);
		netbufWritePropPtr(dst, projectile->ownerprop);
		netbufWritePropPtr(dst, projectile->targetprop);
		if (initrot) {
			netbufWriteCoord(dst, initrot);
		}
		if (prop->obj->type == OBJTYPE_HOVERPROP || prop->obj->type == OBJTYPE_HOVERBIKE) {
			netbufWriteF32(dst, projectile->unk08c);
			netbufWriteF32(dst, projectile->unk098);
			netbufWriteF32(dst, projectile->unk0e0);
			netbufWriteF32(dst, projectile->unk0e4);
			netbufWriteF32(dst, projectile->unk0ec);
			netbufWriteF32(dst, projectile->unk0f0);
		}
	}

	return dst->error;
}

u32 netmsgSvcPropMoveRead(struct netbuf *src, struct netclient *srccl)
{
	const u8 flags = netbufReadU8(src);
	struct prop *prop = netbufReadPropPtr(src);
	struct coord pos; netbufReadCoord(src, &pos);
	RoomNum rooms[8] = { -1 }; netbufReadRooms(src, rooms, ARRAYCOUNT(rooms));

	// read everything before any early return: bytes left unread would be taken for the
	// next message
	struct coord pspeed = { 0.f, 0.f, 0.f };
	struct coord initrot = { 0.f, 0.f, 0.f };
	f32 punk0dc = 0.f;
	u32 pflags = 0;
	s8 pbouncecount = 0;
	struct prop *pownerprop = NULL;
	struct prop *ptargetprop = NULL;
	f32 phover[6] = { 0.f };
	if (flags & (1 << 1)) {
		netbufReadCoord(src, &pspeed);
		punk0dc = netbufReadF32(src);
		pflags = netbufReadU32(src);
		pbouncecount = netbufReadS8(src);
		pownerprop = netbufReadPropPtr(src);
		ptargetprop = netbufReadPropPtr(src);
		if (flags & (1 << 2)) {
			netbufReadCoord(src, &initrot);
		}
		if (flags & (1 << 3)) {
			for (s32 i = 0; i < 6; ++i) {
				phover[i] = netbufReadF32(src);
			}
		}
	}

	if (src->error || !prop) {
		return src->error;
	}

	if (srccl->state < CLSTATE_GAME) {
		return 1;
	}

	prop->pos = pos;

	if (!propRoomsEqual(rooms, prop->rooms)) {
		if (prop->active) {
			propDeregisterRooms(prop);
		}
		roomsCopy(rooms, prop->rooms);
		if (prop->active) {
			propRegisterRooms(prop);
		}
	}

	if (!(flags & (1 << 0))) {
		return src->error;
	}

	if (!prop->obj) {
		sysLogPrintf(LOG_WARNING, "NET: SVC_PROP_MOVE: prop %u should have an obj, but doesn't", prop->syncid);
		return 1;
	}

	if (!(flags & (1 << 1))) {
		if (!prop->parent && (prop->obj->hidden & OBJHFLAG_PROJECTILE) && !g_Vars.normmplayerisrunning) {
			// it has come to rest on the server; stop our own copy of the fall here
			objFreeProjectile(prop->obj);
			func0f069c70(prop->obj, true, true);
		}
		return src->error;
	}

	// create a projectile for this prop if it isn't already there
	func0f0685e4(prop);

	struct projectile *projectile = NULL;
	if (prop->obj->hidden & OBJHFLAG_EMBEDDED) {
		projectile = prop->obj->embedment->projectile;
	} else if (prop->obj->hidden & OBJHFLAG_PROJECTILE) {
		projectile = prop->obj->projectile;
	}

	if (!projectile) {
		sysLogPrintf(LOG_WARNING, "NET: SVC_PROP_MOVE: prop %u should have a projectile, but doesn't", prop->syncid);
		return 1;
	}

	projectile->speed = pspeed;
	projectile->unk0dc = punk0dc;
	projectile->flags = pflags;
	projectile->bouncecount = pbouncecount;
	projectile->ownerprop = pownerprop;
	projectile->targetprop = ptargetprop;

	if (flags & (1 << 2)) {
		mtx4LoadRotation(&initrot, &projectile->mtx);
	}

	if (flags & (1 << 3)) {
		projectile->unk08c = phover[0];
		projectile->unk098 = phover[1];
		projectile->unk0e0 = phover[2];
		projectile->unk0e4 = phover[3];
		projectile->unk0ec = phover[4];
		projectile->unk0f0 = phover[5];
	}

	prop->pos = pos;

	return src->error;
}

u32 netmsgSvcPropSpawnWrite(struct netbuf *dst, struct prop *prop)
{
	const u8 msgflags = (prop->active != 0) | ((prop->obj != NULL) << 1) | ((prop->forcetick != 0) << 2);
	const u8 objtype = prop->obj ? prop->obj->type : 0;

	netbufWriteU8(dst, SVC_PROP_SPAWN);
	netbufWriteU8(dst, msgflags);
	netbufWriteU32(dst, prop->syncid);
	netbufWriteCoord(dst, &prop->pos);
	netbufWriteRooms(dst, prop->rooms, ARRAYCOUNT(prop->rooms));
	netbufWritePropPtr(dst, prop->parent);
	netbufWriteU8(dst, prop->type);
	netbufWriteU8(dst, objtype);
	netbufWriteU8(dst, prop->flags);

	switch (prop->type) {
		case PROPTYPE_WEAPON:
			// dropped gun or projectile
			netbufWriteS16(dst, prop->weapon->base.modelnum);
			netbufWriteU8(dst, prop->weapon->weaponnum);
			netbufWriteS8(dst, prop->weapon->dualweaponnum);
			netbufWriteS8(dst, prop->weapon->unk5d);
			netbufWriteS8(dst, prop->weapon->unk5e);
			netbufWriteU8(dst, prop->weapon->gunfunc);
			netbufWriteS16(dst, prop->weapon->timer240);
			break;
		case PROPTYPE_OBJ:
			// we already send most of the important obj stuff below, so
			netbufWriteS16(dst, prop->obj->modelnum);
			if (objtype == OBJTYPE_AUTOGUN) {
				// thrown laptop probably
				struct autogunobj *autogun = (struct autogunobj *)prop->obj;
				const u8 ownerplayernum = (prop->obj->hidden & 0xf0000000) >> 28;
				netbufWriteU8(dst, autogun->ammoquantity);
				netbufWriteU8(dst, autogun->firecount);
				netbufWriteU8(dst, autogun->targetteam);
				netbufWriteU8(dst, g_Vars.players[ownerplayernum]->client->id);
			}
			break;
		default:
			break;
	}

	if (prop->obj) {
		netbufWriteU32(dst, prop->obj->flags);
		netbufWriteU32(dst, prop->obj->flags2);
		netbufWriteU32(dst, prop->obj->flags3);
		netbufWriteU32(dst, prop->obj->hidden);
		netbufWriteU8(dst, prop->obj->hidden2);
		netbufWriteU16(dst, prop->obj->extrascale);
		netbufWriteS16(dst, prop->obj->pad);
		for (s32 i = 0; i < 3; ++i) {
			for (s32 j = 0; j < 3; ++j) {
				netbufWriteF32(dst, prop->obj->realrot[i][j]);
			}
		}
		if ((prop->obj->hidden & OBJHFLAG_PROJECTILE) && prop->obj->projectile) {
			netbufWriteCoord(dst, &prop->obj->projectile->nextsteppos);
			netbufWritePropPtr(dst, prop->obj->projectile->ownerprop);
			netbufWritePropPtr(dst, prop->obj->projectile->targetprop);
			netbufWriteU32(dst, prop->obj->projectile->flags);
			netbufWriteF32(dst, prop->obj->projectile->unk08c);
			netbufWriteS16(dst, prop->obj->projectile->pickuptimer240);
			netbufWriteS16(dst, prop->obj->projectile->droptype);
			netbufWriteMtxf(dst, &prop->obj->projectile->mtx);
			if (prop->obj->projectile->flags & PROJECTILEFLAG_POWERED) {
				netbufWriteF32(dst, prop->obj->projectile->unk010);
				netbufWriteF32(dst, prop->obj->projectile->unk014);
				netbufWriteF32(dst, prop->obj->projectile->unk018);
			}
		}
	}

	return dst->error;
}

u32 netmsgSvcPropSpawnRead(struct netbuf *src, struct netclient *srccl)
{
	const u8 msgflags = netbufReadU8(src);
	const u32 syncid = netbufReadU32(src);
	struct coord pos; netbufReadCoord(src, &pos);
	RoomNum rooms[8] = { -1 }; netbufReadRooms(src, rooms, ARRAYCOUNT(rooms));
	struct prop *parent = netbufReadPropPtr(src);
	const u8 type = netbufReadU8(src);
	const u8 objtype = netbufReadU8(src);
	const u8 propflags = netbufReadU8(src);

	if (src->error) {
		return src->error;
	}

	if (srccl->state < CLSTATE_GAME) {
		return 1;
	}

	struct prop *prop = (type == PROPTYPE_OBJ && objtype == OBJTYPE_AUTOGUN) ? NULL : propAllocate();

	if (type == PROPTYPE_WEAPON) {
		const s16 modelnum = netbufReadS16(src);
		const u8 weaponnum = netbufReadU8(src);
		const s8 dualweaponnum = netbufReadS8(src);
		const s8 unk5d = netbufReadS8(src);
		const s8 unk5e = netbufReadS8(src);
		const u8 gunfunc = netbufReadU8(src);
		const s16 timer240 = netbufReadS16(src);
		setupLoadModeldef(modelnum);
		struct modeldef *modeldef = g_ModelStates[modelnum].modeldef;
		struct model *model = modelmgrInstantiateModelWithoutAnim(modeldef);
		struct weaponobj *weapon = weaponCreate(prop == NULL, model == NULL, modeldef);
		struct weaponobj tmp = {
			256,                    // extrascale
			0,                      // hidden2
			OBJTYPE_WEAPON,         // type
			0,                      // modelnum
			-1,                     // pad
			OBJFLAG_FALL,           // flags
			0,                      // flags2
			0,                      // flags3
			NULL,                   // prop
			NULL,                   // model
			1, 0, 0,                // realrot
			0, 1, 0,
			0, 0, 1,
			0,                      // hidden
			NULL,                   // geo
			NULL,                   // projectile
			0,                      // damage
			1000,                   // maxdamage
			0xff, 0xff, 0xff, 0x00, // shadecol
			0xff, 0xff, 0xff, 0x00, // nextcol
			0x0fff,                 // floorcol
			0,                      // tiles
			0,                      // weaponnum
			0,                      // unk5d
			0,                      // unk5e
			0,                      // gunfunc
			0,                      // fadeouttimer60
			-1,                     // dualweaponnum
			-1,                     // timer240
			NULL,                   // dualweapon
		};
		*weapon = tmp;
		weapon->base.modelnum = modelnum;
		weapon->weaponnum = weaponnum;
		weapon->unk5d = unk5d;
		weapon->unk5e = unk5e;
		weapon->gunfunc = gunfunc;
		weapon->timer240 = timer240;
		prop = func0f08adc8(weapon, modeldef, prop, model);
	} else if (type == PROPTYPE_OBJ) {
		const s16 modelnum = netbufReadS16(src);
		if (objtype == OBJTYPE_AUTOGUN) {
			// thrown laptop?
			const u8 ammocount = netbufReadU8(src);
			const u8 firecount = netbufReadU8(src);
			const u8 targetteam = netbufReadU8(src);
			const u8 clid = netbufReadU8(src);
			struct player *ownerpl = (clid < NET_MAX_CLIENTS) ? g_NetClients[clid].player : NULL;
			struct autogunobj *obj = (ownerpl && ownerpl->prop) ? laptopDeploy(modelnum, NULL, ownerpl->prop->chr) : NULL;
			if (obj) {
				obj->ammoquantity = ammocount;
				obj->firecount = firecount;
				obj->targetteam = targetteam;
				prop = obj->base.prop;
			}
		}
	}

	if (prop) {
		prop->type = type;
		prop->syncid = syncid;
		prop->pos = pos;
		prop->forcetick = (msgflags & (1 << 2)) != 0;
		// prop->flags = propflags;
		roomsCopy(rooms, prop->rooms);
		if (msgflags & (1 << 0)) {
			propActivate(prop);
			propRegisterRooms(prop);
		} else {
			propPause(prop);
		}
		if (propflags & PROPFLAG_ENABLED) {
			propEnable(prop);
		} else {
			propDisable(prop);
		}
		if (parent) {
			propReparent(prop, parent);
		}
	} else {
		sysLogPrintf(LOG_WARNING, "NET: no prop allocated when spawning prop %u (%u)", syncid, type);
		return 1; // the rest of this message is still unread
	}

	if (msgflags & (1 << 1)) {
		const u32 flags = netbufReadU32(src);
		const u32 flags2 = netbufReadU32(src);
		const u32 flags3 = netbufReadU32(src);
		const u32 hidden = netbufReadHidden(src);
		const u8 hidden2 = netbufReadU8(src);
		const u16 extrascale = netbufReadU16(src);
		const s16 pad = netbufReadS16(src);
		for (s32 i = 0; i < 3; ++i) {
			for (s32 j = 0; j < 3; ++j) {
				prop->obj->realrot[i][j] = netbufReadF32(src);
			}
		}
		if (prop->obj) {
			if (hidden & OBJHFLAG_PROJECTILE) {
				func0f0685e4(prop);
				netbufReadCoord(src, &prop->obj->projectile->nextsteppos);
				prop->obj->projectile->ownerprop = netbufReadPropPtr(src);
				prop->obj->projectile->targetprop = netbufReadPropPtr(src);
				prop->obj->projectile->flags = netbufReadU32(src);
				prop->obj->projectile->unk08c = netbufReadF32(src);
				prop->obj->projectile->pickuptimer240 = netbufReadS16(src);
				prop->obj->projectile->droptype = netbufReadS16(src);
				prop->obj->projectile->flighttime240 = 0;
				netbufReadMtxf(src, &prop->obj->projectile->mtx);
				if (prop->obj->projectile->flags & PROJECTILEFLAG_POWERED) {
					// rocket; get acceleration and realrot
					prop->obj->projectile->unk010 = netbufReadF32(src);
					prop->obj->projectile->unk014 = netbufReadF32(src);
					prop->obj->projectile->unk018 = netbufReadF32(src);
					prop->obj->projectile->powerlimit240 = TICKS(1200);
					prop->obj->projectile->smoketimer240 = TICKS(24);
				}
				if ((type == PROPTYPE_WEAPON && (prop->obj->projectile->flags & PROJECTILEFLAG_00000002)) || objtype == OBJTYPE_AUTOGUN) {
					// this is a thrown projectile, play throw sound
					psCreate(NULL, prop, SFX_THROW, -1, -1, 0, 0, PSTYPE_NONE, NULL, -1, NULL, -1, -1, -1, -1);
				}
			}
			prop->obj->flags = flags;
			prop->obj->flags2 = flags2;
			prop->obj->flags3 = flags3;
			prop->obj->hidden = hidden;
			prop->obj->hidden2 = hidden2;
			prop->obj->extrascale = extrascale;
			prop->obj->pad = pad;
			if (prop->obj->model) {
				modelSetScale(prop->obj->model, prop->obj->model->scale * ((f32)extrascale / 256.f));
			}
		}
	}

	// just in case
	prop->pos = pos;

	return src->error;
}

u32 netmsgSvcPropDamageWrite(struct netbuf *dst, struct prop *prop, f32 damage, struct coord *pos, s32 weaponnum, s32 playernum)
{
	if (!prop || !prop->obj) {
		return dst->error;
	}
	netbufWriteU8(dst, SVC_PROP_DAMAGE);
	netbufWritePropPtr(dst, prop);
	netbufWriteCoord(dst, pos);
	netbufWriteF32(dst, prop->obj->damage);
	// mission scripts change some objects' health (Chicago's taxi takes several shots), and
	// scripts only run on the host
	netbufWriteS16(dst, prop->obj->maxdamage);
	netbufWriteF32(dst, damage);
	netbufWriteS8(dst, weaponnum);
	netbufWriteS8(dst, playernum);
	netbufWriteU32(dst, prop->obj->hidden & ~(OBJHFLAG_PROJECTILE | OBJHFLAG_EMBEDDED));
	return dst->error;
}

u32 netmsgSvcPropDamageRead(struct netbuf *src, struct netclient *srccl)
{
	struct prop *prop = netbufReadPropPtr(src);
	struct coord pos; netbufReadCoord(src, &pos);
	const f32 damagepre = netbufReadF32(src);
	const s16 maxdamage = netbufReadS16(src);
	const f32 damage = netbufReadF32(src);
	const s8 weaponnum = netbufReadS8(src);
	const s8 playernum = netbufReadS8(src);
	const u32 hidden = netbufReadHidden(src);
	if (srccl->state < CLSTATE_GAME) {
		return src->error;
	}
	if (prop && prop->obj && prop->type != PROPTYPE_PLAYER && prop->type != PROPTYPE_CHR && !src->error) {
		prop->obj->damage = damagepre;
		prop->obj->maxdamage = maxdamage;
		// Whether it is flying, stuck in something or on its way out is this machine's own
		// business. (A rocket caught in a blast on the host arrived here marked as being
		// deleted, and vanished without going off; the host's removal message follows anyway.)
		const u32 ours = OBJHFLAG_PROJECTILE | OBJHFLAG_EMBEDDED | OBJHFLAG_DELETING;
		prop->obj->hidden = (hidden & ~ours) | (prop->obj->hidden & ours);
		objDamage(prop->obj, -damage, &pos, weaponnum, playernum);
	}
	return src->error;
}

u32 netmsgSvcPropPickupWrite(struct netbuf *dst, struct netclient *actcl, struct prop *prop, const s32 tickop)
{
	netbufWriteU8(dst, SVC_PROP_PICKUP);
	netbufWriteU8(dst, actcl->id);
	netbufWriteS8(dst, tickop);
	netbufWritePropPtr(dst, prop);
	sysLogPrintf(LOG_NOTE | LOGFLAG_NOCON, "NET: client %u picked up prop %u (type %u, weapon %d)", actcl->id, prop->syncid,
		prop->type, (prop->type == PROPTYPE_WEAPON && prop->weapon) ? prop->weapon->weaponnum : -1);
	return dst->error;
}

u32 netmsgSvcPropPickupRead(struct netbuf *src, struct netclient *srccl)
{
	const u8 clid = netbufReadU8(src);
	const s8 tickop = netbufReadS8(src);
	struct prop *prop = netbufReadPropPtr(src);
	if (src->error || !prop || srccl->state < CLSTATE_GAME) {
		if (!src->error && clid == g_NetLocalClient->id) {
			sysLogPrintf(LOG_WARNING, "NET: the host gave us a pickup we don't have here");
		}
		return src->error;
	}

	struct netclient *actcl = g_NetClients + clid;

	const s32 prevplayernum = g_Vars.currentplayernum;
	setCurrentPlayerNum(actcl->playernum);

	propPickupByPlayer(prop, true);
	if (tickop != TICKOP_NONE) {
		propExecuteTickOperation(prop, tickop);
	}

	setCurrentPlayerNum(prevplayernum);

	return src->error;
}

u32 netmsgSvcPropUseWrite(struct netbuf *dst, struct prop *prop, struct netclient *usercl, const s32 tickop)
{
	netbufWriteU8(dst, SVC_PROP_USE);
	netbufWritePropPtr(dst, prop);
	netbufWriteU8(dst, usercl->id);
	netbufWriteS8(dst, tickop);
	return dst->error;
}

u32 netmsgSvcPropUseRead(struct netbuf *src, struct netclient *srccl)
{
	struct prop *prop = netbufReadPropPtr(src);
	const u8 clid = netbufReadU8(src);
	const s8 tickop = netbufReadS8(src);

	if (!prop || srccl->state < CLSTATE_GAME) {
		return src->error;
	}

	struct netclient *actcl = &g_NetClients[clid];

	const s32 prevplayernum = g_Vars.currentplayernum;
	setCurrentPlayerNum(actcl->playernum);

	s32 ownop;
	switch (prop->type) {
		case PROPTYPE_OBJ:
		case PROPTYPE_WEAPON:
			if (!prop->obj || prop->obj->type != OBJTYPE_LIFT) {
				ownop = propobjInteract(prop);
			} else {
				ownop = TICKOP_NONE;
			}
			break;
		default:
			// NOTE: doors and lifts are handled with SVC_PROP_DOOR/_LIFT
			// TODO: eventually remove this message completely
			ownop = TICKOP_NONE;
			break;
	}

	propExecuteTickOperation(prop, tickop);

	setCurrentPlayerNum(prevplayernum);

	return src->error;
}

u32 netmsgSvcPropDoorWrite(struct netbuf *dst, struct prop *prop, struct netclient *usercl)
{
	if (prop->type != PROPTYPE_DOOR || !prop->door) {
		return dst->error;
	}

	struct doorobj *door = prop->door;

	netbufWriteU8(dst, SVC_PROP_DOOR);
	netbufWritePropPtr(dst, prop);
	netbufWriteU8(dst, usercl ? usercl->id : NET_NULL_CLIENT);
	netbufWriteS8(dst, door->mode);
	netbufWriteU32(dst, door->base.flags);
	netbufWriteU32(dst, door->base.hidden);

	return dst->error;
}

// A mission script put a door straight into its open state (set_door_open, e.g. the lift doors
// at the end of Investigation's intro), which doesn't go through doorSetMode and so was never
// sent: the host could walk out and everyone else stayed shut in. Open it there the way a
// late joiner gets an open door.
void netmsgDoorOpenedByScript(struct prop *prop)
{
	if (g_NetMode != NETMODE_SERVER || !prop || prop->type != PROPTYPE_DOOR || !prop->door) {
		return;
	}

	netbufWriteU8(&g_NetMsgRel, SVC_PROP_DOOR);
	netbufWritePropPtr(&g_NetMsgRel, prop);
	netbufWriteU8(&g_NetMsgRel, NET_NULL_CLIENT);
	netbufWriteS8(&g_NetMsgRel, DOORMODE_OPENING);
	netbufWriteU32(&g_NetMsgRel, prop->door->base.flags);
	netbufWriteU32(&g_NetMsgRel, prop->door->base.hidden);
}

/*
 * Room lights: mission scripts turn them off (Extraction starts in the dark), dim them or make
 * them flicker, and scripts only run on the host. The host sends a room's whole light state
 * when a script changes it, and to anyone who joins later.
 */

u32 netmsgSvcRoomLightsWrite(struct netbuf *dst, s32 roomnum)
{
	const struct room *room = &g_Rooms[roomnum];
	netbufWriteU8(dst, SVC_ROOM_LIGHTS);
	netbufWriteS16(dst, roomnum);
	netbufWriteU8(dst, (room->flags & ROOMFLAG_LIGHTSOFF) ? 1 : 0);
	netbufWriteU8(dst, room->lightop);
	netbufWriteF32(dst, room->lightop_to_frac);
	netbufWriteF32(dst, room->lightop_from_frac);
	netbufWriteF32(dst, room->lightop_duration240);
	netbufWriteS16(dst, room->lightop_timer240);
	netbufWriteF32(dst, room->lightop_cur_frac);
	return dst->error;
}

// host: a script changed this room's lights
void netmsgRoomLightsChanged(s32 roomnum)
{
	if (g_NetMode == NETMODE_SERVER && roomnum >= 0 && roomnum < g_Vars.roomcount) {
		netmsgSvcRoomLightsWrite(&g_NetMsgRel, roomnum);
	}
}

// host: whether someone joining needs this room's lights
bool netmsgRoomLightsChangedSinceStart(s32 roomnum)
{
	// (a finished transition leaves no lightop behind, only the brightness it ended at)
	return (g_Rooms[roomnum].flags & ROOMFLAG_LIGHTSOFF) || g_Rooms[roomnum].lightop != LIGHTOP_NONE
		|| g_Rooms[roomnum].lightop_cur_frac != 1.f;
}

u32 netmsgSvcRoomLightsRead(struct netbuf *src, struct netclient *srccl)
{
	const s16 roomnum = netbufReadS16(src);
	const u8 off = netbufReadU8(src);
	const u8 lightop = netbufReadU8(src);
	const f32 to = netbufReadF32(src);
	const f32 from = netbufReadF32(src);
	const f32 duration = netbufReadF32(src);
	const s16 timer = netbufReadS16(src);
	const f32 cur = netbufReadF32(src);

	if (src->error || srccl->state < CLSTATE_GAME || roomnum < 0 || roomnum >= g_Vars.roomcount) {
		return src->error;
	}
	if (!(to == to && from == from && duration == duration && cur == cur) || lightop > LIGHTOP_HIGHLIGHT) {
		return src->error;
	}

	struct room *room = &g_Rooms[roomnum];
	if (((room->flags & ROOMFLAG_LIGHTSOFF) != 0) != (off != 0)) {
		roomSetLightsOn(roomnum, !off);
	}
	room->lightop = lightop;
	room->lightop_to_frac = to;
	room->lightop_from_frac = from;
	room->lightop_duration240 = duration;
	room->lightop_timer240 = timer;
	room->lightop_cur_frac = cur;
	room->flags |= ROOMFLAG_LIGHTS_DIRTY;

	return src->error;
}

/*
 * Hovercars: objects that a mission script drives along a path (Investigation's cleaning
 * bots, the cars in Chicago). They move in hovercarTick, which follows what the object's
 * own AI list says, and AI lists only run on the host: on everyone else they never left
 * their starting spot. The host sends where each one is and which way it faces a few times
 * a second, and the others glide theirs there.
 */

#define NETHOVER_MAX 24

struct nethover {
	u32 syncid;
	struct coord pos;
	RoomNum rooms[8];
	f32 roty, rotx, rotz;
	f32 realrot[3][3]; // what it looks like: scripts also turn parked cars directly
	u32 tick;
};

static struct nethover g_NetHoverSent[NETHOVER_MAX];   // host: what we last sent
static struct nethover g_NetHoverTarget[NETHOVER_MAX]; // client: where the host has it

static inline bool netPropIsHovercar(struct prop *prop)
{
	return prop && prop->type == PROPTYPE_OBJ && prop->obj && prop->obj->type == OBJTYPE_HOVERCAR;
}

// the slot for syncid in table, or a free one (stale slots from an earlier stage are freed)
static struct nethover *netHoverSlot(struct nethover *table, u32 syncid, bool *isnew)
{
	struct nethover *freeslot = NULL;

	for (s32 i = 0; i < NETHOVER_MAX; ++i) {
		struct nethover *h = &table[i];
		if (h->syncid == syncid) {
			*isnew = false;
			return h;
		}
		if (h->syncid && !netPropIsHovercar(netPropBySyncId(h->syncid))) {
			h->syncid = 0;
		}
		if (!h->syncid && !freeslot) {
			freeslot = h;
		}
	}

	if (freeslot) {
		memset(freeslot, 0, sizeof(*freeslot));
		freeslot->syncid = syncid;
	}

	*isnew = true;
	return freeslot;
}

static inline bool netHoverRotDiffers(f32 a[3][3], f32 b[3][3], f32 eps)
{
	for (s32 i = 0; i < 3; ++i) {
		for (s32 j = 0; j < 3; ++j) {
			if (fabsf(a[i][j] - b[i][j]) > eps) {
				return true;
			}
		}
	}
	return false;
}

static inline f32 netHoverAngleDiff(f32 from, f32 to)
{
	f32 diff = to - from;
	while (diff > M_PI) diff -= M_BADTAU;
	while (diff < -M_PI) diff += M_BADTAU;
	return diff;
}

void netmsgHoverServerTick(void)
{
	static u32 next = 0;

	if (g_NetMode != NETMODE_SERVER || g_Vars.normmplayerisrunning) {
		return;
	}
	// a few times a second (next is reset if the tick counter restarted with a new session)
	if (g_NetTick < next && next - g_NetTick <= 3) {
		return;
	}
	next = g_NetTick + 3;

	struct prop *list[NETHOVER_MAX];
	struct nethover *slots[NETHOVER_MAX];
	s32 n = 0;

	for (s32 i = 0; i < g_Vars.maxprops && n < NETHOVER_MAX; ++i) {
		struct prop *prop = &g_Vars.props[i];
		if (!prop->syncid || prop->parent || !netPropIsHovercar(prop)) {
			continue;
		}

		struct hovercarobj *hov = (struct hovercarobj *)prop->obj;
		bool isnew;
		struct nethover *h = netHoverSlot(g_NetHoverSent, prop->syncid, &isnew);
		if (!h) {
			continue;
		}

		const f32 dx = prop->pos.x - h->pos.x, dy = prop->pos.y - h->pos.y, dz = prop->pos.z - h->pos.z;
		const bool moved = isnew
			|| dx * dx + dy * dy + dz * dz > 0.25f
			|| fabsf(netHoverAngleDiff(h->roty, hov->roty)) > 0.001f
			|| fabsf(netHoverAngleDiff(h->rotx, hov->rotx)) > 0.001f
			|| fabsf(netHoverAngleDiff(h->rotz, hov->rotz)) > 0.001f
			|| netHoverRotDiffers(h->realrot, hov->base.realrot, 0.0001f);

		// unchanged ones go out once a second too, for anyone who joined since
		if (!moved && g_NetTick - h->tick < 60) {
			continue;
		}

		list[n] = prop;
		slots[n] = h;
		++n;
	}

	if (!n) {
		return;
	}

	netbufWriteU8(&g_NetMsg, SVC_HOVER);
	netbufWriteU8(&g_NetMsg, (u8)n);

	for (s32 k = 0; k < n; ++k) {
		struct prop *prop = list[k];
		struct hovercarobj *hov = (struct hovercarobj *)prop->obj;
		netbufWritePropPtr(&g_NetMsg, prop);
		netbufWriteCoord(&g_NetMsg, &prop->pos);
		netbufWriteRooms(&g_NetMsg, prop->rooms, ARRAYCOUNT(prop->rooms));
		netbufWriteF32(&g_NetMsg, hov->roty);
		netbufWriteF32(&g_NetMsg, hov->rotx);
		netbufWriteF32(&g_NetMsg, hov->rotz);
		for (s32 i = 0; i < 3; ++i) {
			for (s32 j = 0; j < 3; ++j) {
				netbufWriteF32(&g_NetMsg, hov->base.realrot[i][j]);
			}
		}

		slots[k]->pos = prop->pos;
		slots[k]->roty = hov->roty;
		slots[k]->rotx = hov->rotx;
		slots[k]->rotz = hov->rotz;
		memcpy(slots[k]->realrot, hov->base.realrot, sizeof(slots[k]->realrot));
		slots[k]->tick = g_NetTick;
	}
}

u32 netmsgSvcHoverRead(struct netbuf *src, struct netclient *srccl)
{
	const u8 n = netbufReadU8(src);

	for (u8 k = 0; k < n && !src->error; ++k) {
		const u32 syncid = netbufReadU32(src);
		struct coord pos;
		RoomNum rooms[8];
		for (s32 i = 0; i < ARRAYCOUNT(rooms); ++i) {
			rooms[i] = -1;
		}
		netbufReadCoord(src, &pos);
		netbufReadRooms(src, rooms, ARRAYCOUNT(rooms));
		const f32 roty = netbufReadF32(src);
		const f32 rotx = netbufReadF32(src);
		const f32 rotz = netbufReadF32(src);
		f32 realrot[3][3];
		bool rotok = true;
		for (s32 i = 0; i < 3; ++i) {
			for (s32 j = 0; j < 3; ++j) {
				realrot[i][j] = netbufReadF32(src);
				if (!(realrot[i][j] == realrot[i][j])) {
					rotok = false;
				}
			}
		}

		if (src->error || srccl->state < CLSTATE_GAME || !syncid) {
			continue;
		}
		if (!(roty == roty && rotx == rotx && rotz == rotz && pos.x == pos.x && pos.y == pos.y && pos.z == pos.z)) {
			continue;
		}

		struct prop *prop = netPropBySyncId(syncid);
		if (!netPropIsHovercar(prop)) {
			continue;
		}

		bool isnew;
		struct nethover *h = netHoverSlot(g_NetHoverTarget, syncid, &isnew);
		if (!h) {
			continue;
		}

		h->pos = pos;
		memcpy(h->rooms, rooms, sizeof(h->rooms));
		h->roty = roty;
		h->rotx = rotx;
		h->rotz = rotz;
		if (rotok) {
			memcpy(h->realrot, realrot, sizeof(h->realrot));
		} else {
			memcpy(h->realrot, ((struct hovercarobj *)prop->obj)->base.realrot, sizeof(h->realrot));
		}
		h->tick = isnew ? 0 : 1;
	}

	return src->error;
}

// client: instead of the hovercar's own movement (its AI doesn't run here)
void netmsgHoverClientTick(struct prop *prop)
{
	struct nethover *h = NULL;

	for (s32 i = 0; i < NETHOVER_MAX; ++i) {
		if (g_NetHoverTarget[i].syncid == prop->syncid && prop->syncid) {
			h = &g_NetHoverTarget[i];
			break;
		}
	}

	if (!h) {
		return;
	}

	struct hovercarobj *hov = (struct hovercarobj *)prop->obj;
	const f32 dx = h->pos.x - prop->pos.x, dy = h->pos.y - prop->pos.y, dz = h->pos.z - prop->pos.z;

	// updates come about 20 times a second: close most of the gap each frame, jump if far
	// (or the first time, so it doesn't fly over from its starting pad)
	f32 f = 0.35f * g_Vars.lvupdate60freal;
	if (f > 1.f || h->tick == 0 || dx * dx + dy * dy + dz * dz > 400.f * 400.f) {
		f = 1.f;
	}
	h->tick = 1;

	struct coord pos = {
		prop->pos.x + dx * f,
		prop->pos.y + dy * f,
		prop->pos.z + dz * f,
	};
	RoomNum rooms[8];

	if (f >= 1.f) {
		memcpy(rooms, h->rooms, sizeof(rooms));
	} else {
		func0f065e74(&prop->pos, prop->rooms, &pos, rooms);
		if (rooms[0] < 0) {
			memcpy(rooms, h->rooms, sizeof(rooms));
		}
	}

	// a parked car faces the way its pad does while its angles stay at 0 until a script drives
	// it, so leave the facing alone until the host's angles actually change
	const bool turned = fabsf(netHoverAngleDiff(hov->roty, h->roty)) > 0.0001f
		|| fabsf(netHoverAngleDiff(hov->rotx, h->rotx)) > 0.0001f
		|| fabsf(netHoverAngleDiff(hov->rotz, h->rotz)) > 0.0001f;

	if (!turned && netHoverRotDiffers(hov->base.realrot, h->realrot, 0.001f)) {
		// turned by a script, not by driving: take the host's look as it is
		mtx3Copy(h->realrot, hov->base.realrot);
	}

	hovercarSetNetPose(prop, &pos, rooms, turned,
		hov->roty + netHoverAngleDiff(hov->roty, h->roty) * f,
		hov->rotx + netHoverAngleDiff(hov->rotx, h->rotx) * f,
		hov->rotz + netHoverAngleDiff(hov->rotz, h->rotz) * f);
}

u32 netmsgSvcPropDoorRead(struct netbuf *src, struct netclient *srccl)
{
	struct prop *prop = netbufReadPropPtr(src);
	const u8 clid = netbufReadU8(src);
	const s8 doormode = netbufReadS8(src);
	const u32 flags = netbufReadU32(src);
	const u32 hidden = netbufReadHidden(src);

	struct netclient *actcl = (clid == NET_NULL_CLIENT) ? NULL : &g_NetClients[clid];

	if (!prop || srccl->state < CLSTATE_GAME) {
		return src->error;
	}

	if (!prop->door || prop->type != PROPTYPE_DOOR) {
		sysLogPrintf(LOG_WARNING, "NET: SVC_PROP_DOOR: prop %u should be a door, but isn't", prop->syncid);
		return src->error;
	}

	const s32 prevplayernum = g_Vars.currentplayernum;
	if (actcl) {
		setCurrentPlayerNum(actcl->playernum);
	}

	doorSetMode(prop->door, doormode);
	prop->door->base.hidden = hidden;
	prop->door->base.flags = flags;

	if (actcl) {
		setCurrentPlayerNum(prevplayernum);
	}

	return src->error;
}

u32 netmsgSvcPropLiftWrite(struct netbuf *dst, struct prop *prop)
{
	if (prop->type != PROPTYPE_OBJ || !prop->obj || prop->obj->type != OBJTYPE_LIFT) {
		return dst->error;
	}

	struct liftobj *lift = (struct liftobj *)prop->obj;

	netbufWriteU8(dst, SVC_PROP_LIFT);
	netbufWritePropPtr(dst, prop);
	netbufWriteS8(dst, lift->levelcur);
	netbufWriteS8(dst, lift->levelaim);
	netbufWriteF32(dst, lift->accel);
	netbufWriteF32(dst, lift->speed);
	netbufWriteF32(dst, lift->dist);
	netbufWriteU32(dst, lift->base.flags);
	netbufWriteCoord(dst, &prop->pos);
	netbufWriteRooms(dst, prop->rooms, ARRAYCOUNT(prop->rooms));

	return dst->error;
}

u32 netmsgSvcPropLiftRead(struct netbuf *src, struct netclient *srccl)
{
	struct prop *prop = netbufReadPropPtr(src);
	const s8 levelcur = netbufReadS8(src);
	const s8 levelaim = netbufReadS8(src);
	const f32 accel = netbufReadF32(src);
	const f32 speed = netbufReadF32(src);
	const f32 dist = netbufReadF32(src);
	const u32 flags = netbufReadU32(src);
	struct coord pos; netbufReadCoord(src, &pos);
	RoomNum rooms[8]; netbufReadRooms(src, rooms, ARRAYCOUNT(rooms));

	if (!prop || srccl->state < CLSTATE_GAME) {
		return src->error;
	}

	if (!prop->obj || prop->type != PROPTYPE_OBJ || prop->obj->type != OBJTYPE_LIFT) {
		sysLogPrintf(LOG_WARNING, "NET: SVC_PROP_LIFT: prop %u should be a lift, but isn't", prop->syncid);
		return src->error;
	}

	struct liftobj *lift = (struct liftobj *)prop->obj;
	lift->levelcur = levelcur;
	lift->levelaim = levelaim;
	lift->speed = speed;
	lift->dist = dist;
	lift->accel = accel;
	lift->base.flags = flags;

	prop->pos = pos;

	if (!propRoomsEqual(rooms, prop->rooms)) {
		if (prop->active) {
			propDeregisterRooms(prop);
		}
		roomsCopy(rooms, prop->rooms);
		if (prop->active) {
			propRegisterRooms(prop);
		}
	}

	return src->error;
}

u32 netmsgSvcChrDamageWrite(struct netbuf *dst, struct chrdata *chr, f32 damage, struct coord *vector, struct gset *gset,
		struct prop *aprop, s32 hitpart, bool damageshield, struct prop *prop2, s32 side, s16 *arg11, bool explosion, struct coord *explosionpos)
{
	const u8 flags = damageshield | (explosion << 1) | ((gset != NULL) << 2) |
		((aprop != NULL) << 3) | ((prop2 != NULL) << 4) | ((arg11 != NULL) << 5) | ((explosionpos != NULL) << 6);

	netbufWriteU8(dst, SVC_CHR_DAMAGE);
	netbufWriteU8(dst, flags);
	netbufWritePropPtr(dst, chr->prop);
	netbufWriteF32(dst, damage);
	netbufWriteCoord(dst, vector);
	netbufWriteS16(dst, hitpart);
	netbufWriteS16(dst, side);
	if (gset) {
		netbufWriteGset(dst, gset);
	}
	if (aprop) {
		netbufWritePropPtr(dst, aprop);
	}
	if (prop2) {
		netbufWritePropPtr(dst, prop2);
	}
	if (arg11) {
		netbufWriteS16(dst, arg11[0]);
		netbufWriteS16(dst, arg11[1]);
		netbufWriteS16(dst, arg11[2]);
	}
	if (explosionpos) {
		netbufWriteCoord(dst, explosionpos);
	}

	return dst->error;
}

u32 netmsgSvcChrDamageRead(struct netbuf *src, struct netclient *srccl)
{
	const u8 flags = netbufReadU8(src);
	struct prop *chrprop = netbufReadPropPtr(src);
	const f32 damage = netbufReadF32(src);
	struct coord vector; netbufReadCoord(src, &vector);
	const s16 hitpart = netbufReadS16(src);
	const s16 side = netbufReadS16(src);

	struct gset gsetvalue;
	struct gset *gset = NULL;
	if (flags & (1 << 2)) {
		netbufReadGset(src, &gsetvalue);
		gset = &gsetvalue;
	}

	// (these two are often things only the host has an id for, like the gun in the attacker's
	// hand: not finding them is normal)
	struct prop *aprop = (flags & (1 << 3)) ? netPropBySyncId(netbufReadU32(src)) : NULL;
	struct prop *prop2 = (flags & (1 << 4)) ? netPropBySyncId(netbufReadU32(src)) : NULL;

	s16 arg11[3], *arg11ptr = NULL;
	if (flags & (1 << 5)) {
		arg11[0] = netbufReadS16(src);
		arg11[1] = netbufReadS16(src);
		arg11[2] = netbufReadS16(src);
		arg11ptr = arg11;
	}

	struct coord explosionpos, *explosionposptr = NULL;
	if (flags & (1 << 6)) {
		netbufReadCoord(src, &explosionpos);
		explosionposptr = &explosionpos;
	}

	if (src->error || srccl->state < CLSTATE_GAME) {
		return src->error;
	}

	if (!chrprop || !chrprop->chr) {
		// we don't have this chr (any more); not worth dropping the rest of the packet over
		return src->error;
	}

	const bool damageshield = (flags & (1 << 0)) != 0;
	const bool explosion = (flags & (1 << 1)) != 0;

	const s32 prevplayernum = g_Vars.currentplayernum;
	if (chrprop->type == PROPTYPE_PLAYER) {
		setCurrentPlayerNum(playermgrGetPlayerNumByProp(chrprop));
	}

	chrDamage(chrprop->chr, damage, &vector, gset, aprop, hitpart, damageshield, prop2, NULL, NULL, side, arg11ptr, explosion, explosionposptr);

	if (chrprop->type == PROPTYPE_PLAYER) {
		setCurrentPlayerNum(prevplayernum);
	}

	return src->error;
}

u32 netmsgSvcChrDisarmWrite(struct netbuf *dst, struct chrdata *chr, struct prop *aprop, u8 weaponnum, f32 wpndamage, struct coord *wpnpos)
{
	netbufWriteU8(dst, SVC_CHR_DISARM);
	netbufWritePropPtr(dst, chr->prop);
	netbufWritePropPtr(dst, aprop);
	netbufWriteU8(dst, weaponnum);
	netbufWriteF32(dst, wpndamage);
	if (wpndamage > 0.f && wpnpos) {
		netbufWriteCoord(dst, wpnpos);
	}
	return dst->error;
}

u32 netmsgSvcChrDisarmRead(struct netbuf *src, struct netclient *srccl)
{
	struct prop *chrprop = netbufReadPropPtr(src);
	struct prop *aprop = netbufReadPropPtr(src);
	const u8 weaponnum = netbufReadU8(src);
	const f32 weapondmg = netbufReadF32(src);
	struct coord pos = { 0.f, 0.f, 0.f };
	if (weapondmg > 0.f) {
		netbufReadCoord(src, &pos); // (before any early return)
	}

	if (src->error || srccl->state < CLSTATE_GAME) {
		return src->error;
	}

	if (!chrprop || !chrprop->chr) {
		return 1;
	}

	struct chrdata *chr = chrprop->chr;

	if (chrprop->type == PROPTYPE_CHR) {
		return src->error;
	}

	if (weapondmg > 0.f) {
		// someone shot a grenade the chr is holding, explode that shit
		struct weaponobj *weapon = NULL;
		if (chr->weapons_held[0] && chr->weapons_held[0]->weapon) {
			weapon = chr->weapons_held[0]->weapon;
		} else if (chr->weapons_held[1] && chr->weapons_held[1]->weapon) {
			weapon = chr->weapons_held[1]->weapon;
		} else {
			sysLogPrintf(LOG_WARNING, "NET: trying to explode chr %u's gun, but there's no gun", chrprop->syncid);
			return src->error;
		}
		objSetDropped(chrprop, DROPTYPE_DEFAULT);
		chr->hidden |= CHRHFLAG_DROPPINGITEM;
		objDamage(&weapon->base, -weapondmg, &pos, weaponnum, g_Vars.currentplayernum);
		return src->error;
	}

	const s32 prevplayernum = g_Vars.currentplayernum;
	setCurrentPlayerNum(playermgrGetPlayerNumByProp(chrprop));

	struct player *player = g_Vars.currentplayer;

	if (weaponHasFlag(weaponnum, WEAPONFLAG_UNDROPPABLE) || weaponnum > WEAPON_RCP45 || weaponnum <= WEAPON_UNARMED) {
		setCurrentPlayerNum(prevplayernum);
		return src->error;
	}

	if (weaponnum == WEAPON_RCP120) {
		player->devicesactive &= ~DEVICE_CLOAKRCP120;
	}

	if (weaponnum == WEAPON_CLOAKINGDEVICE) {
		player->devicesactive &= ~DEVICE_CLOAKDEVICE;
	}

	weaponDeleteFromChr(chr, HAND_RIGHT);
	weaponDeleteFromChr(chr, HAND_LEFT);

	invRemoveItemByNum(weaponnum);

	player->hands[1].state = HANDSTATE_IDLE;
	player->hands[1].ejectstate = EJECTSTATE_INIT;
	player->hands[1].ejecttype = EJECTTYPE_GUN;
	player->hands[0].ejectstate = EJECTSTATE_INIT;
	player->hands[0].ejecttype = EJECTTYPE_GUN;
	player->hands[0].state = HANDSTATE_IDLE;

	if (player->visionmode == VISIONMODE_SLAYERROCKET) {
		struct weaponobj *rocket = g_Vars.currentplayer->slayerrocket;
		if (rocket && rocket->base.prop) {
			rocket->timer240 = 0;
		}
		player->visionmode = VISIONMODE_NORMAL;
	}

	bgunEquipWeapon2(HAND_RIGHT, WEAPON_UNARMED);
	bgunEquipWeapon2(HAND_LEFT, WEAPON_NONE);

	setCurrentPlayerNum(prevplayernum);

	return src->error;
}

/* guards dropping things and being removed */

static inline bool netmsgIsSyncedGuard(const struct prop *prop)
{
	// simulants handle their own drops (see botinv.c); players have their own messages
	return prop && prop->type == PROPTYPE_CHR && prop->chr && !prop->chr->aibot && prop->syncid;
}

void netmsgOnChrDropItem(struct prop *chrprop, struct prop *item, u32 droptype)
{
	if (g_NetMode != NETMODE_SERVER || !g_NetLocalClient || g_NetLocalClient->state < CLSTATE_GAME) {
		return;
	}
	if (!netmsgIsSyncedGuard(chrprop) || !item || !item->syncid) {
		return;
	}
	if (item->syncid > (u32)g_Vars.maxprops) {
		// made mid-stage, clients don't have it; objDrop sends SVC_PROP_SPAWN for it instead
		return;
	}
	netbufWriteU8(&g_NetMsgRel, SVC_CHR_DROP);
	netbufWritePropPtr(&g_NetMsgRel, chrprop);
	netbufWritePropPtr(&g_NetMsgRel, item);
	netbufWriteU8(&g_NetMsgRel, droptype);
}

u32 netmsgSvcChrDropRead(struct netbuf *src, struct netclient *srccl)
{
	struct prop *chrprop = netbufReadPropPtr(src);
	struct prop *item = netbufReadPropPtr(src);
	const u8 droptype = netbufReadU8(src);

	if (src->error || srccl->state < CLSTATE_GAME) {
		return src->error;
	}

	if (!netmsgIsSyncedGuard(chrprop) || !item || !item->obj || item->parent != chrprop) {
		// already dropped here, or not something we know about
		return src->error;
	}

	// same as the server, but let go of it right away instead of on the chr's next tick:
	// the server's SVC_PROP_MOVE with where and how fast it was thrown comes right
	// behind this, and it has to land on a prop that's already loose
	// (just this item, the same way objDropRecursively does each child)
	objSetDropped(item, droptype);
	objDropRecursively(item, false);
	objDrop(item, false);

	return src->error;
}

void netmsgOnChrRemove(struct prop *chrprop)
{
	if (g_NetMode != NETMODE_SERVER || !g_NetLocalClient || g_NetLocalClient->state < CLSTATE_GAME) {
		return;
	}
	if (!netmsgIsSyncedGuard(chrprop)) {
		return;
	}
	netbufWriteU8(&g_NetMsgRel, SVC_CHR_REMOVE);
	netbufWritePropPtr(&g_NetMsgRel, chrprop);
}

u32 netmsgSvcChrRemoveRead(struct netbuf *src, struct netclient *srccl)
{
	struct prop *chrprop = netbufReadPropPtr(src);

	if (src->error || srccl->state < CLSTATE_GAME) {
		return src->error;
	}

	if (netmsgIsSyncedGuard(chrprop)) {
		// the chr's next tick removes it (and drops whatever it was dropping)
		netchrAllowRemove(chrprop->chr);
		chrprop->chr->hidden |= CHRHFLAG_DELETING;
	}

	return src->error;
}

/* guards spawned by mission scripts */

void netmsgOnChrSpawn(struct prop *prop, u32 spawnflags)
{
	if (g_NetMode != NETMODE_SERVER || !g_NetLocalClient || g_NetLocalClient->state < CLSTATE_GAME) {
		return;
	}
	if (!prop || prop->type != PROPTYPE_CHR || !prop->chr || prop->chr->aibot || !prop->syncid) {
		return;
	}

	struct chrdata *chr = prop->chr;
	sysLogPrintf(LOG_NOTE | LOGFLAG_NOCON, "NET: chr %d spawned mid-stage, syncid %u", chr->chrnum, prop->syncid);
	netchrSetSpawnFlags(chr, spawnflags);
	netmsgSvcChrSpawnWrite(&g_NetMsgRel, prop);
}

// (also for someone who joins later: the guard as it is now)
u32 netmsgSvcChrSpawnWrite(struct netbuf *dst, struct prop *prop)
{
	struct chrdata *chr = prop->chr;
	RoomNum rooms[8];
	s32 n = 0;
	// (the list has garbage after its end mark)
	for (; n < ARRAYCOUNT(rooms) - 1 && prop->rooms[n] >= 0; ++n) {
		rooms[n] = prop->rooms[n];
	}
	for (; n < ARRAYCOUNT(rooms); ++n) {
		rooms[n] = -1;
	}
	netbufWriteU8(dst, SVC_CHR_SPAWN);
	netbufWriteU32(dst, prop->syncid);
	netbufWriteS16(dst, chr->bodynum);
	netbufWriteS16(dst, chr->headnum);
	netbufWriteS16(dst, chr->chrnum);
	netbufWriteU32(dst, netchrGetSpawnFlags(chr));
	netbufWriteCoord(dst, &prop->pos);
	netbufWriteRooms(dst, rooms, ARRAYCOUNT(rooms));
	netbufWriteF32(dst, chrGetInverseTheta(chr));
	return dst->error;
}

u32 netmsgSvcChrSpawnRead(struct netbuf *src, struct netclient *srccl)
{
	const u32 syncid = netbufReadU32(src);
	const s16 bodynum = netbufReadS16(src);
	const s16 headnum = netbufReadS16(src);
	const s16 chrnum = netbufReadS16(src);
	const u32 spawnflags = netbufReadU32(src);
	struct coord pos; netbufReadCoord(src, &pos);
	RoomNum rooms[8] = { -1 }; netbufReadRooms(src, rooms, ARRAYCOUNT(rooms));
	const f32 angle = netbufReadF32(src);

	if (src->error || srccl->state < CLSTATE_GAME) {
		return src->error;
	}

	for (s32 i = 0; i < g_Vars.maxprops; ++i) {
		if (g_Vars.props[i].syncid == syncid) {
			// already have it
			return src->error;
		}
	}

	struct model *model = bodyAllocateModel(bodynum, headnum, spawnflags);
	if (!model) {
		sysLogPrintf(LOG_WARNING, "NET: SVC_CHR_SPAWN: could not allocate body %d head %d", bodynum, headnum);
		return src->error;
	}

	// the AI list doesn't matter, clients don't run AI
	struct prop *prop = chrAllocate(model, &pos, rooms, angle, ailistFindById(GAILIST_IDLE));
	if (!prop) {
		modelmgrFreeModel(model);
		sysLogPrintf(LOG_WARNING, "NET: SVC_CHR_SPAWN: no free chr slot for syncid %u", syncid);
		return src->error;
	}

	// same as chrSpawnAtCoord
	propActivateThisFrame(prop);
	propEnable(prop);

	struct chrdata *chr = prop->chr;
	chr->headnum = headnum;
	chr->bodynum = bodynum;
	chr->race = bodyGetRace(bodynum);
	chr->flags = 0;
	chr->flags2 = 0;
	chr->hidden2 |= CHRH2FLAG_SPAWNED;
	if (spawnflags & SPAWNFLAG_NOBLOOD) {
		chr->noblood = true;
	}

	prop->syncid = syncid;
	if (chrnum >= 0 && chrnum != chr->chrnum && !chrFindByLiteralId(chrnum)) {
		chrSetChrnum(chr, chrnum);
	}

	netchrOnClientSpawn(chr);

	return src->error;
}

/* world objects the server got rid of */

void netmsgOnPropFree(struct prop *prop)
{
	if (g_NetMode != NETMODE_SERVER || !g_NetLocalClient || g_NetLocalClient->state < CLSTATE_GAME) {
		return;
	}
	// only loose things in the world; held items go with their holder, and
	// (in Combat Sim too: fade-outs and pool reuse happen per machine, so they don't match up)
	if (!prop->syncid || prop->parent || !prop->obj) {
		return;
	}
	netbufWriteU8(&g_NetMsgRel, SVC_PROP_REMOVE);
	netbufWritePropPtr(&g_NetMsgRel, prop);
	netbufWriteU8(&g_NetMsgRel, 0);
}

// TICKOP_FREE on the host: a player or simulant took it, it faded out, etc. Things that
// regenerate (Combat Sim weapons and ammo on their pads) go into their regen wait instead.
// Player pickups are also sent as SVC_PROP_PICKUP first; the client skips the duplicate.
void netmsgOnPropTickFree(struct prop *prop)
{
	if (g_NetMode != NETMODE_SERVER || !g_NetLocalClient || g_NetLocalClient->state < CLSTATE_GAME) {
		return;
	}
	// (prop->obj is already NULL here when objFree let go of a thing that doesn't regen)
	if (!prop->syncid || prop->parent
			|| (prop->type != PROPTYPE_WEAPON && prop->type != PROPTYPE_OBJ)) {
		return;
	}
	if (netjoinTestLoseMessage()) {
		// --net-desynctest: pretend this one never arrived
		return;
	}
	netbufWriteU8(&g_NetMsgRel, SVC_PROP_REMOVE);
	netbufWritePropPtr(&g_NetMsgRel, prop);
	netbufWriteU8(&g_NetMsgRel, (prop->obj && (prop->obj->hidden2 & OBJH2FLAG_CANREGEN)) ? 1 : 0);
}

// returns true if the thing was still here
s32 netmsgPropRemoveApply(u32 syncid, s32 regen, s32 timeleft)
{
	s32 applied = false;

	// don't use netbufReadPropPtr: it's normal for the prop to be gone already (picked up)
	for (s32 i = 0; i < g_Vars.maxprops; ++i) {
		struct prop *prop = &g_Vars.props[i];
		if (prop->syncid == syncid) {
			if (prop->type == PROPTYPE_CHR) {
				// a guard the host no longer has (a joiner's snapshot or the resync says so)
				if (netmsgIsSyncedGuard(prop) && !(prop->chr->hidden & CHRHFLAG_DELETING)) {
					netchrAllowRemove(prop->chr);
					prop->chr->hidden |= CHRHFLAG_DELETING;
					applied = true;
				}
				break;
			}
			if (prop->type != PROPTYPE_OBJ && prop->type != PROPTYPE_WEAPON && prop->type != PROPTYPE_DOOR) {
				break;
			}
			struct defaultobj *obj = prop->obj;
			if (!obj || prop->parent || (obj->hidden & (OBJHFLAG_GONE | OBJHFLAG_DELETING))) {
				// already taken or on its way out here
				break;
			}
			applied = true;
			if (netrocketOnRemove(prop)) {
				break;
			}
			if (regen && (obj->hidden2 & OBJH2FLAG_CANREGEN)) {
				// same as a pickup on the host: hide it and start the regen wait
				objFree(obj, false, true);
				propExecuteTickOperation(prop, TICKOP_FREE);
				if (timeleft > 0 && prop->timetoregen > 0) {
					// taken a while ago (we have only just joined)
					prop->timetoregen = timeleft;
				}
			} else if (g_Vars.normmplayerisrunning) {
				// free it now; OBJHFLAG_DELETING only takes effect when the obj ticks, and
				// guns lying out of everyone's sight don't
				objFreePermanently(obj, true);
			} else {
				obj->hidden |= OBJHFLAG_DELETING;
			}
			break;
		}
	}

	return applied;
}

u32 netmsgSvcPropRemoveRead(struct netbuf *src, struct netclient *srccl)
{
	const u32 syncid = netbufReadU32(src);
	const u8 regen = netbufReadU8(src);
	const s16 timeleft = (regen & 2) ? netbufReadS16(src) : 0;

	if (src->error || srccl->state < CLSTATE_GAME) {
		return src->error;
	}

	netmsgPropRemoveApply(syncid, regen & 1, timeleft);

	return src->error;
}

/* kills and the scoreboard: SVC_MP_KILL, SVC_MP_SCORES */

// Player numbers differ between machines (each puts its own player first), so chrs are
// named by a key: a player by its client id, a simulant by its bot slot (0x80 | slot).

s32 g_NetApplyingKill = false;
s32 g_NetHostRespawnSecs = 0;

static u32 g_NetScoresHash = 0;
static u32 g_NetScoresNextTick = 0;

static u8 netmsgMpChrKey(s32 chrindex)
{
	if (chrindex < 0 || chrindex >= g_MpNumChrs) {
		return 0xff;
	}
	const s32 mpindex = func0f18d074(chrindex);
	if (mpindex < 0) {
		return 0xff;
	}
	if (mpindex >= MAX_PLAYERS) {
		return 0x80 | (mpindex - MAX_PLAYERS);
	}
	struct netclient *cl = g_PlayerConfigsArray[mpindex].client;
	return cl ? cl->id : 0xff;
}

static s32 netmsgMpChrFromKey(u8 key)
{
	struct mpchrconfig *cfg = NULL;

	if (key == 0xff) {
		return -1;
	}

	if (key & 0x80) {
		if ((key & 0x7f) >= MAX_BOTS) {
			return -1;
		}
		cfg = &g_BotConfigsArray[key & 0x7f].base;
	} else {
		if (key >= NET_MAX_CLIENTS || !g_NetClients[key].config) {
			return -1;
		}
		cfg = &g_NetClients[key].config->base;
	}

	for (s32 i = 0; i < g_MpNumChrs; ++i) {
		if (g_MpAllChrConfigPtrs[i] == cfg) {
			return i;
		}
	}

	return -1;
}

u32 netmsgSvcMpKillWrite(struct netbuf *dst, s32 aplayernum, s32 vplayernum)
{
	if (!g_NetLocalClient || g_NetLocalClient->state < CLSTATE_GAME) {
		return dst->error;
	}
	sysLogPrintf(LOG_NOTE, "NET: kill: %d killed %d", aplayernum, vplayernum);
	netbufWriteU8(dst, SVC_MP_KILL);
	netbufWriteU8(dst, netmsgMpChrKey(aplayernum));
	netbufWriteU8(dst, netmsgMpChrKey(vplayernum));
	return dst->error;
}

u32 netmsgSvcMpKillRead(struct netbuf *src, struct netclient *srccl)
{
	const u8 akey = netbufReadU8(src);
	const u8 vkey = netbufReadU8(src);

	if (src->error || srccl->state < CLSTATE_GAME || !g_Vars.mplayerisrunning) {
		return src->error;
	}

	const s32 a = netmsgMpChrFromKey(akey);
	const s32 v = netmsgMpChrFromKey(vkey);

	if (a < 0 && v < 0) {
		return src->error;
	}

	// a player who was killed dies here and now, before the SVC_PLAYER_STATS that says so,
	// or the death would clear the "killed by" message we're about to show
	if (v >= 0 && v < PLAYERCOUNT() && g_Vars.players[v] && g_Vars.players[v]->prop && !g_Vars.players[v]->isdead) {
		const s32 prevplayernum = g_Vars.currentplayernum;
		setCurrentPlayerNum(v);
		playerDieByShooter(a >= 0 ? a : v, true);
		setCurrentPlayerNum(prevplayernum);
	}

	sysLogPrintf(LOG_NOTE, "NET: kill: %d killed %d", a, v);

	g_NetApplyingKill = true;
	mpstatsRecordDeath(a, v);
	g_NetApplyingKill = false;

	return src->error;
}

static u32 netmsgMpScoresHash(void)
{
	u32 h = 2166136261u;
	for (s32 i = 0; i < g_MpNumChrs; ++i) {
		const struct mpchrconfig *cfg = g_MpAllChrConfigPtrs[i];
		if (!cfg) {
			continue;
		}
		h = (h ^ (u16)cfg->numdeaths) * 16777619u;
		h = (h ^ (u16)cfg->numpoints) * 16777619u;
		for (s32 j = 0; j < MAX_MPCHRS; ++j) {
			h = (h ^ (u16)cfg->killcounts[j]) * 16777619u;
		}
	}
	return h;
}

u32 netmsgSvcMpScoresWrite(struct netbuf *dst)
{
	const s32 n = g_MpNumChrs;
	netbufWriteU8(dst, SVC_MP_SCORES);
	netbufWriteU8(dst, n);
	for (s32 i = 0; i < n; ++i) {
		const struct mpchrconfig *cfg = g_MpAllChrConfigPtrs[i];
		netbufWriteU8(dst, cfg ? netmsgMpChrKey(i) : 0xff);
		netbufWriteS16(dst, cfg ? cfg->numdeaths : 0);
		netbufWriteS16(dst, cfg ? cfg->numpoints : 0);
	}
	for (s32 i = 0; i < n; ++i) {
		const struct mpchrconfig *cfg = g_MpAllChrConfigPtrs[i];
		for (s32 j = 0; j < n; ++j) {
			const s32 mpindex = func0f18d074(j);
			netbufWriteS16(dst, (cfg && mpindex >= 0) ? cfg->killcounts[mpindex] : 0);
		}
	}
	return dst->error;
}

u32 netmsgSvcMpScoresRead(struct netbuf *src, struct netclient *srccl)
{
	const u8 n = netbufReadU8(src);
	if (src->error || n > MAX_MPCHRS) {
		return 1;
	}

	u8 keys[MAX_MPCHRS];
	s16 deaths[MAX_MPCHRS];
	s16 points[MAX_MPCHRS];
	s16 kills[MAX_MPCHRS][MAX_MPCHRS];

	for (s32 i = 0; i < n; ++i) {
		keys[i] = netbufReadU8(src);
		deaths[i] = netbufReadS16(src);
		points[i] = netbufReadS16(src);
	}
	for (s32 i = 0; i < n; ++i) {
		for (s32 j = 0; j < n; ++j) {
			kills[i][j] = netbufReadS16(src);
		}
	}

	if (src->error || srccl->state < CLSTATE_GAME || !g_Vars.mplayerisrunning) {
		return src->error;
	}

	s32 local[MAX_MPCHRS];
	s32 localmp[MAX_MPCHRS];
	for (s32 i = 0; i < n; ++i) {
		local[i] = netmsgMpChrFromKey(keys[i]);
		localmp[i] = (local[i] >= 0) ? func0f18d074(local[i]) : -1;
	}

	for (s32 i = 0; i < n; ++i) {
		if (local[i] < 0 || !g_MpAllChrConfigPtrs[local[i]]) {
			continue;
		}
		struct mpchrconfig *cfg = g_MpAllChrConfigPtrs[local[i]];
		cfg->numdeaths = deaths[i];
		cfg->numpoints = points[i];
		for (s32 j = 0; j < n; ++j) {
			if (localmp[j] >= 0) {
				cfg->killcounts[localmp[j]] = kills[i][j];
			}
		}
	}

	return src->error;
}

void netmsgMpScoresTick(void)
{
	if (g_NetMode != NETMODE_SERVER || !g_Vars.mplayerisrunning || !g_NetLocalClient || g_NetLocalClient->state < CLSTATE_GAME) {
		g_NetScoresHash = 0;
		g_NetScoresNextTick = 0;
		return;
	}

	const u32 h = netmsgMpScoresHash();
	if (h == g_NetScoresHash && g_NetTick < g_NetScoresNextTick) {
		return;
	}

	g_NetScoresHash = h;
	g_NetScoresNextTick = g_NetTick + 300;
	netmsgSvcMpScoresWrite(&g_NetMsgRel);
}

/* hit markers: SVC_HITMARK */

u32 netmsgSvcHitmarkWrite(struct netclient *dstcl, bool kill)
{
	++g_NetLagHits;
	if (!dstcl || dstcl->state < CLSTATE_GAME || !dstcl->peer) {
		return 0;
	}
	u8 data[8];
	struct netbuf buf = { .data = data, .size = sizeof(data) };
	netbufStartWrite(&buf);
	netbufWriteU8(&buf, SVC_HITMARK);
	netbufWriteU8(&buf, kill ? 1 : 0);
	if (!buf.error) {
		netSend(dstcl, &buf, false, NETCHAN_DEFAULT);
	}
	return buf.error;
}

u32 netmsgSvcHitmarkRead(struct netbuf *src, struct netclient *srccl)
{
	const u8 flags = netbufReadU8(src);
	if (src->error || srccl->state < CLSTATE_GAME || !g_NetLocalClient->player) {
		return src->error;
	}
	if (flags & 1) {
		sysLogPrintf(LOG_NOTE, "NET: hit marker: kill");
	}
	hudextHitmark(g_NetLocalClient->player, (flags & 1) != 0);
	return src->error;
}
