#ifndef _IN_NETMSG_H
#define _IN_NETMSG_H

#include <PR/ultratypes.h>
#include "net/net.h"
#include "net/netbuf.h"

#define SVC_BAD           0x00 // trash
#define SVC_NOP           0x01 // does nothing
#define SVC_AUTH          0x02 // auth response, sent in response to CLC_AUTH
#define SVC_CHAT          0x03 // chat message
#define SVC_STAGE_START   0x10 // start level
#define SVC_STAGE_END     0x11 // end level
#define SVC_PLAYER_MOVE   0x20 // player movement and inputs
#define SVC_PLAYER_GUNS   0x21 // player gun state
#define SVC_PLAYER_STATS  0x22 // player stats (health etc)
#define SVC_PROP_MOVE     0x30 // prop movement
#define SVC_PROP_SPAWN    0x31 // new prop spawned
#define SVC_PROP_DAMAGE   0x32 // prop was damaged
#define SVC_PROP_PICKUP   0x33 // prop was picked up
#define SVC_PROP_USE      0x34 // door/lift/etc was used
#define SVC_PROP_DOOR     0x35 // door state changed
#define SVC_PROP_LIFT     0x36 // lift state changed
#define SVC_PROP_REMOVE   0x37 // object in the world was freed (mission games)
#define SVC_PROP_STATE    0x38 // what a script changed about an object: shown, locked, destroyed... (netcoop.c)
#define SVC_CHR_MOVE      0x40 // chr snapshots (position, animation, aim)
#define SVC_CHR_SHOT      0x41 // chr fired a shot
#define SVC_CHR_DAMAGE    0x42 // chr was damaged
#define SVC_CHR_DISARM    0x43 // chr's weapons were dropped
#define SVC_CHR_DROP      0x44 // guard dropped something it was holding or carrying
#define SVC_CHR_REMOVE    0x45 // guard was removed (e.g. its corpse faded out)
#define SVC_CHR_SPAWN     0x46 // a mission script spawned a guard
#define SVC_OBJECTIVES    0x50 // objective statuses changed
#define SVC_HUDMSG        0x51 // hud message from a mission script
#define SVC_MISSIONSTATE  0x52 // alarm, gas and countdown timer
#define SVC_MUSIC         0x53 // a mission script changed the music
#define SVC_ANTI_SPAWN    0x54 // counter-op: a player took over this guard (netcoop.c)
#define SVC_MP_KILL       0x60 // someone killed someone (combat sim)
#define SVC_MP_SCORES     0x61 // the whole scoreboard (sent when it changes)
#define SVC_HITMARK       0x62 // your shot hit someone (just to the shooter)
#define SVC_SLOT          0x64 // a player slot got a new owner mid-match, or lost it (netjoin.c)
#define SVC_RESYNC        0x65 // what exists on the host right now, so clients can repair differences (netjoin.c)
#define SVC_SCENARIO      0x66 // Combat Simulator scenario state: the hill, the victim, who has the briefcase (netscen.c)
#define SVC_ROOM_LIGHTS   0x69 // a room's lights: off, dimmed, flickering (mission scripts)
#define SVC_HOVER         0x68 // where scripted hover vehicles and bots are (hovercars: cleaning bots, cars)
#define SVC_ROCKET        0x67 // a Slayer guided rocket: whose it is, where it is, that it is gone (netrocket.c)
#define SVC_NETINFO       0x63 // who is connected: names, ping, packet loss, ready marks (nethud.c)

#define CLC_BAD      0x00 // trash
#define CLC_NOP      0x01 // does nothing
#define CLC_AUTH     0x02 // auth request, sent immediately after connecting
#define CLC_CHAT     0x03 // chat message
#define CLC_MOVE     0x04 // player input
#define CLC_SETTINGS 0x05 // player settings changed
#define CLC_READY    0x06 // ready mark in the lobby
#define CLC_PROPREQ  0x07 // the resync showed things we don't have: send them again
#define CLC_ROCKET   0x08 // where the Slayer rocket we are flying is (netrocket.c)

u32 netmsgClcAuthWrite(struct netbuf *dst);
u32 netmsgClcAuthRead(struct netbuf *src, struct netclient *srccl);
u32 netmsgClcChatWrite(struct netbuf *dst, const char *str);
u32 netmsgClcChatRead(struct netbuf *src, struct netclient *srccl);
u32 netmsgClcMoveWrite(struct netbuf *dst);
u32 netmsgClcMoveRead(struct netbuf *src, struct netclient *srccl);
u32 netmsgClcSettingsWrite(struct netbuf *dst);
u32 netmsgClcSettingsRead(struct netbuf *src, struct netclient *srccl);

u32 netmsgSvcAuthWrite(struct netbuf *dst, struct netclient *authcl);
u32 netmsgSvcAuthRead(struct netbuf *src, struct netclient *srccl);
u32 netmsgSvcChatWrite(struct netbuf *dst, const char *str);
u32 netmsgSvcChatRead(struct netbuf *src, struct netclient *srccl);
u32 netmsgSvcStageStartWrite(struct netbuf *dst);
u32 netmsgSvcStageStartWriteJoin(struct netbuf *dst); // for a client joining mid-match
u32 netmsgSvcStageStartRead(struct netbuf *src, struct netclient *srccl);
u32 netmsgSvcStageEndWrite(struct netbuf *dst);
u32 netmsgSvcStageEndRead(struct netbuf *src, struct netclient *srccl);
u32 netmsgSvcPlayerMoveWrite(struct netbuf *dst, struct netclient *movecl);
u32 netmsgSvcPlayerMoveRead(struct netbuf *src, struct netclient *srccl);
u32 netmsgSvcPlayerStatsWrite(struct netbuf *dst, struct netclient *actcl);
u32 netmsgSvcPlayerStatsRead(struct netbuf *src, struct netclient *srccl);
u32 netmsgSvcPropSpawnWrite(struct netbuf *dst, struct prop *prop);
u32 netmsgSvcPropSpawnRead(struct netbuf *src, struct netclient *srccl);
u32 netmsgSvcPropMoveWrite(struct netbuf *dst, struct prop *prop, struct coord *initrot);
u32 netmsgSvcPropMoveRead(struct netbuf *src, struct netclient *srccl);
u32 netmsgSvcPropDamageWrite(struct netbuf *dst, struct prop *prop, f32 damage, struct coord *pos, s32 weaponnum, s32 playernum);
u32 netmsgSvcPropDamageRead(struct netbuf *src, struct netclient *srccl);
u32 netmsgSvcPropPickupWrite(struct netbuf *dst, struct netclient *actcl, struct prop *prop, const s32 tickop);
u32 netmsgSvcPropPickupRead(struct netbuf *src, struct netclient *srccl);
u32 netmsgSvcPropUseWrite(struct netbuf *dst, struct prop *prop, struct netclient *usercl, const s32 tickop);
u32 netmsgSvcPropUseRead(struct netbuf *src, struct netclient *srccl);
u32 netmsgSvcPropDoorWrite(struct netbuf *dst, struct prop *prop, struct netclient *usercl);
void netmsgDoorOpenedByScript(struct prop *prop);
void netmsgHoverServerTick(void);
void netmsgRoomLightsChanged(s32 roomnum);
bool netmsgRoomLightsChangedSinceStart(s32 roomnum);
u32 netmsgSvcRoomLightsWrite(struct netbuf *dst, s32 roomnum);
u32 netmsgSvcRoomLightsRead(struct netbuf *src, struct netclient *srccl);
u32 netmsgSvcHoverRead(struct netbuf *src, struct netclient *srccl);
void netmsgHoverClientTick(struct prop *prop);
u32 netmsgSvcPropDoorRead(struct netbuf *src, struct netclient *srccl);
u32 netmsgSvcPropLiftWrite(struct netbuf *dst, struct prop *prop);
u32 netmsgSvcPropLiftRead(struct netbuf *src, struct netclient *srccl);
u32 netmsgSvcChrDamageWrite(struct netbuf *dst, struct chrdata *chr, f32 damage, struct coord *vector, struct gset *gset, struct prop *aprop, s32 hitpart, bool damageshield, struct prop *prop2, s32 side, s16 *arg11, bool explosion, struct coord *explosionpos);
u32 netmsgSvcChrDamageRead(struct netbuf *src, struct netclient *srccl);
u32 netmsgSvcChrDisarmWrite(struct netbuf *dst, struct chrdata *chr, struct prop *attacker, u8 weaponnum, f32 wpndamage, struct coord *wpnpos);
u32 netmsgSvcChrDisarmRead(struct netbuf *src, struct netclient *srccl);

void netmsgOnChrDropItem(struct prop *chrprop, struct prop *item, u32 droptype);
u32 netmsgSvcChrDropRead(struct netbuf *src, struct netclient *srccl);
void netmsgOnChrRemove(struct prop *chrprop);
u32 netmsgSvcChrRemoveRead(struct netbuf *src, struct netclient *srccl);
void netmsgOnChrSpawn(struct prop *prop, u32 spawnflags);
u32 netmsgSvcChrSpawnWrite(struct netbuf *dst, struct prop *prop);
u32 netmsgSvcChrSpawnRead(struct netbuf *src, struct netclient *srccl);
void netmsgOnPropFree(struct prop *prop);
void netmsgOnPropTickFree(struct prop *prop);
s32 netmsgPropRemoveApply(u32 syncid, s32 regen, s32 timeleft);
u32 netmsgSvcPropRemoveRead(struct netbuf *src, struct netclient *srccl);
u32 netmsgSvcChrMoveRead(struct netbuf *src, struct netclient *srccl);
u32 netmsgSvcChrShotWrite(struct netbuf *dst, struct chrdata *chr, s32 handnum, bool beam, struct coord *from, struct coord *to, bool hitbg, bool paint);
u32 netmsgSvcChrShotRead(struct netbuf *src, struct netclient *srccl);

// kills, the scoreboard and hit markers
extern s32 g_NetApplyingKill;
u32 netmsgSvcMpKillWrite(struct netbuf *dst, s32 aplayernum, s32 vplayernum);
u32 netmsgSvcMpKillRead(struct netbuf *src, struct netclient *srccl);
u32 netmsgSvcMpScoresWrite(struct netbuf *dst);
u32 netmsgSvcMpScoresRead(struct netbuf *src, struct netclient *srccl);
void netmsgMpScoresTick(void);
u32 netmsgSvcHitmarkWrite(struct netclient *dstcl, bool kill);
u32 netmsgSvcHitmarkRead(struct netbuf *src, struct netclient *srccl);

#endif
