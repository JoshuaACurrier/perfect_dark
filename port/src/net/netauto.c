// Automation and debugging helpers for net games.
//
// Command line flags:
//   --net-name NAME          local player name
//   --net-autostart N        (host) start the match once N players (including the host) are in the lobby
//   --net-stage NUM          (host) stage for the auto-started match, e.g. 0x1f (Complex)
//   --net-sims N             (host) number of simulants in the auto-started match
//   --net-simdiff N          (host) simulant profile: 0 meat, 1 easy, 2 normal, 3 hard, 4 perfect, 5 dark
//   --net-scenario N         (host) MPSCENARIO_*
//   --net-hilltime SECS      (host) King of the Hill: seconds to hold the hill for a point, on top of the game's 10
//   --net-coop STAGE         (host) start a co-op mission on STAGE (e.g. 0x30 Defection) instead of Combat Sim
//   --net-difficulty N       (host) co-op difficulty: 0 agent, 1 special agent, 2 perfect agent
//   --net-teams              (host) teams on: the players and every other simulant against the rest
//   --net-hudtest            keep the hit marker on screen (for screenshots)
//   --net-autoquit SECS      quit the game SECS seconds after the match starts
//   --net-autoabort SECS     (host) abort the mission SECS seconds after it starts, to test the end screens
//   --net-rounds N           (host) auto-start up to N matches in a row (each needs --net-autoabort or a
//                            normal ending, then a way back to the lobby); default 1
//   --net-autokill SECS      (host) every SECS seconds, shoot the chr nearest to one of the players
//   --net-autoko             (host) with --net-autokill, knock them out instead of shooting them
//   --net-autocar SECS       (host) every SECS seconds, shoot every hovercar once (bots, flying cars)
//   --net-autorobot SECS     (host) every SECS seconds, robots (Chicago) fire at the nearest player
//   --net-body N             local player's Combat Sim character (MPBODY_* number), with its usual head
//   --net-breakglass SECS    (host) break every pane of glass in the stage at SECS; every copy given this
//                            flag logs how many panes are whole, to compare
//   --net-autoalarm SECS     (host) alarm and a 60 s countdown on at SECS, both off at 2*SECS
//   --net-bondkill SECS      (host) in co-op or counter-op, a buddy kills the host's player every SECS seconds
//   --net-cheats MASK        (host) turn on these cheats (bit = CHEAT_* number; 64-bit, e.g. 0x4 invincible)
//   --net-autopilot [SEED]   drive the local player with scripted input
//   --net-aimtest            (host) everyone spawns with a CMP150 and there is no score limit; with
//                            --net-sims 0 and --net-autopilot the host walks up to the other player and
//                            strafes in front of them. (client, with --net-autopilot) keep the sights on the
//                            nearest character in sight, as drawn, and hold fire. At --net-autoquit the host
//                            logs how far the client's aim line was from its target at several rewinds.
//   --net-nolagcomp          (host) turn lag compensation off for this run
//   --net-lagbias TICKS      (host) rewind TICKS 60ths more (or less, if negative) than measured
//   --net-dump FILE          write chr state to FILE every --net-dump-interval ticks (default 10)
//   --net-lag MS             delay every outgoing packet by MS milliseconds
//   --net-jitter MS          add up to MS milliseconds of random extra delay
//   --net-loss PCT           drop PCT percent of outgoing unreliable packets

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "platform.h"
#include "net/netenet.h"
#include "game/player.h"
#include "net/net.h"
#include "net/netauto.h"
#include "net/netlag.h"
#include "net/nethud.h"
#include "net/netbuf.h"
#include "types.h"
#include "constants.h"
#include "data.h"
#include "bss.h"
#include "game/chraction.h"
#include "game/propsnd.h"
#include "game/menu.h"
#include "game/propobj.h"
#include "game/pdmode.h"
#include "game/title.h"
#include "game/mplayer/mplayer.h"
#include "game/mplayer/setup.h"
#include "game/footstep.h"
#include "lib/model.h"
#include "lib/main.h"
#include "system.h"
#include "texpack.h"
#include "net/netchr.h"
#include "game/bondgun.h"
#include "game/playermgr.h"

extern u32 g_MixerSpatialBlocks; // mixer.c
extern u32 g_MixerMuffledBlocks;
extern u32 g_MixerLimitedSamples;
extern u32 g_MixerClippedSamples;
extern u32 g_MixerOutputSamples;
extern u32 g_PsOcclusionTests;   // propsnd.c
extern u32 g_PsOccludedTests;

s32 g_NetAutopilot = 0;

static s32 g_NetAutoStartPlayers = 0;
static s32 g_NetAutoStage = -1;
static s32 g_NetAutoSims = -1;
static s32 g_NetAutoSimDiff = BOTDIFF_NORMAL;
static s32 g_NetAutoScenario = -1;
static s32 g_NetAutoWeapon = -1;
static s32 g_NetAutoAltFire = 0;
static s32 g_NetAutoAimTest = 0;
static s32 g_NetAutoCoopStage = -1;
static s32 g_NetAutoAnti = false;
static s32 g_NetAutoDifficulty = 0;
static s32 g_NetAutoQuitSecs = 0;
static s32 g_NetAutoAbortSecs = 0;
static s32 g_NetAutoAborted = 0;
static s32 g_NetAutoRounds = 1;
static u32 g_NetAutoMatchTicks = 0;
static s32 g_NetAutoKillSecs = 0;
static s32 g_NetAutoKo = 0;
static s32 g_NetAutoCarSecs = 0;
static s32 g_NetAutoRobotSecs = 0;
static s32 g_NetAutoAnimSecs = 0;
static s32 g_NetAutoAntiKillSecs = 0;
static s32 g_NetAutoBondKillSecs = 0;
static s32 g_NetAutoHudTest = 0;
static s32 g_NetAutoTeams = 0;
static s32 g_NetAutoAlarmSecs = 0;
static s32 g_NetAutoBody = -1;
static s32 g_NetAutoBreakGlassSecs = 0;
static u64 g_NetAutoCheats = 0;
static const char *g_NetAutoName = NULL;

static s32 g_NetAutoStarted = 0;
static u32 g_NetAutoReadyTick = 0;
static u32 g_NetAutoGameTicks = 0;

static FILE *g_NetDumpFile = NULL;
static s32 g_NetDumpInterval = 10;

static u32 g_NetSimLag = 0;
static u32 g_NetSimJitter = 0;
static u32 g_NetSimLoss = 0;

static u32 g_NetAutopilotSeed = 1;

/* init */

void netAutoInit(void)
{
	g_NetAutoName = sysArgGetString("--net-name");
	g_NetAutoStartPlayers = sysArgGetInt("--net-autostart", 0);
	g_NetAutoStage = sysArgGetInt("--net-stage", -1);
	g_NetAutoSims = sysArgGetInt("--net-sims", -1);
	g_NetAutoSimDiff = sysArgGetInt("--net-simdiff", BOTDIFF_NORMAL);
	g_NetAutoScenario = sysArgGetInt("--net-scenario", -1);
	g_NetAutoWeapon = sysArgGetInt("--net-weapon", -1);
	g_NetAutoAltFire = sysArgCheck("--net-altfire");
	g_NetAutoCoopStage = sysArgGetInt("--net-coop", -1);
	if (sysArgGetInt("--net-anti", -1) > 0) {
		g_NetAutoCoopStage = sysArgGetInt("--net-anti", -1);
		g_NetAutoAnti = true;
	}
	g_NetAutoDifficulty = sysArgGetInt("--net-difficulty", 0);
	g_NetAutoQuitSecs = sysArgGetInt("--net-autoquit", 0);
	g_NetAutoAbortSecs = sysArgGetInt("--net-autoabort", 0);
	g_NetAutoRounds = sysArgGetInt("--net-rounds", 1);
	g_NetAutoKillSecs = sysArgGetInt("--net-autokill", 0);
	g_NetAutoKo = sysArgCheck("--net-autoko");
	g_NetAutoCarSecs = sysArgGetInt("--net-autocar", 0);
	g_NetAutoRobotSecs = sysArgGetInt("--net-autorobot", 0);
	g_NetAutoAnimSecs = sysArgGetInt("--net-autoanim", 0);
	g_NetAutoAntiKillSecs = sysArgGetInt("--net-antikill", 0);
	g_NetAutoBondKillSecs = sysArgGetInt("--net-bondkill", 0);
	g_NetAutoHudTest = sysArgCheck("--net-hudtest");
	g_NetAutoTeams = sysArgCheck("--net-teams");
	g_NetAutoAimTest = sysArgCheck("--net-aimtest");
	g_NetLagMeasure = g_NetAutoAimTest;
	if (sysArgCheck("--net-nolagcomp")) {
		g_NetLagComp = 0;
	}
	g_NetLagBias = (f32)sysArgGetInt("--net-lagbias", 0);
	g_NetAutoAlarmSecs = sysArgGetInt("--net-autoalarm", 0);
	g_NetAutoBody = sysArgGetInt("--net-body", -1);
	g_NetAutoBreakGlassSecs = sysArgGetInt("--net-breakglass", 0);
	const char *cheats = sysArgGetString("--net-cheats");
	g_NetAutoCheats = (cheats && cheats[0]) ? strtoull(cheats, NULL, 0) : 0;

	if (g_NetAutoSims > MAX_BOTS) {
		g_NetAutoSims = MAX_BOTS;
	}

	if (sysArgCheck("--net-autopilot")) {
		g_NetAutopilot = 1;
		const s32 seed = sysArgGetInt("--net-autopilot", 0);
		g_NetAutopilotSeed = seed > 0 ? seed : 1;
	}

	const s32 lag = sysArgGetInt("--net-lag", 0);
	const s32 jitter = sysArgGetInt("--net-jitter", 0);
	const s32 loss = sysArgGetInt("--net-loss", 0);
	g_NetSimLag = lag > 0 ? lag : 0;
	g_NetSimJitter = jitter > 0 ? jitter : 0;
	g_NetSimLoss = (loss > 0) ? (loss > 100 ? 100 : loss) : 0;
	if (g_NetSimLag || g_NetSimJitter || g_NetSimLoss) {
		sysLogPrintf(LOG_NOTE, "NET: simulating %ums lag, %ums jitter, %u%% loss", g_NetSimLag, g_NetSimJitter, g_NetSimLoss);
	}

	const char *dumppath = sysArgGetString("--net-dump");
	if (dumppath && dumppath[0]) {
		g_NetDumpFile = fopen(dumppath, "wb");
		if (g_NetDumpFile) {
			fprintf(g_NetDumpFile, "tick,syncid,type,x,y,z,theta,act,anim,frame,dead,damage,weapon,room,ms\n");
			sysLogPrintf(LOG_NOTE, "NET: dumping chr state to %s", dumppath);
		} else {
			sysLogPrintf(LOG_WARNING, "NET: could not open dump file %s", dumppath);
		}
		const s32 interval = sysArgGetInt("--net-dump-interval", 10);
		g_NetDumpInterval = interval > 0 ? interval : 1;
	}
}

void netAutoApplyName(void)
{
	if (g_NetAutoName && g_NetAutoName[0]) {
		snprintf(g_PlayerConfigsArray[0].base.name, sizeof(g_PlayerConfigsArray[0].base.name), "%s\n", g_NetAutoName);
	}
	if (g_NetAutoBody >= 0 && g_NetAutoBody < ARRAYCOUNT(g_MpBodies)) {
		g_PlayerConfigsArray[0].base.mpbodynum = g_NetAutoBody;
		g_PlayerConfigsArray[0].base.mpheadnum = mpGetMpheadnumByMpbodynum(g_NetAutoBody);
	}
}

/* autostart */

extern MenuItemHandlerResult menuhandlerAcceptMission(s32 operation, struct menuitem *item, union handlerdata *data);

static void netAutoStartCoop(void)
{
	g_MissionConfig.iscoop = !g_NetAutoAnti;
	g_MissionConfig.isanti = g_NetAutoAnti;
	g_MissionConfig.pdmode = false;
	g_MissionConfig.stagenum = g_NetAutoCoopStage;
	g_MissionConfig.difficulty = (g_NetAutoDifficulty >= DIFF_A && g_NetAutoDifficulty <= DIFF_PA) ? g_NetAutoDifficulty : DIFF_A;
	g_MissionConfig.stageindex = 0;
	for (s32 i = 0; i < NUM_SOLOSTAGES; ++i) {
		if (g_SoloStages[i].stagenum == (u32)g_NetAutoCoopStage) {
			g_MissionConfig.stageindex = i;
			break;
		}
	}

	sysLogPrintf(LOG_NOTE, "NET: autostart: co-op on stage 0x%02x, difficulty %d", g_MissionConfig.stagenum, g_MissionConfig.difficulty);

	menuhandlerAcceptMission(MENUOP_SET, NULL, NULL);
}

static void netAutoStartMatch(void)
{
	if (g_NetAutoCheats) {
		g_CheatsEnabledBank0 = (u32)g_NetAutoCheats;
		g_CheatsEnabledBank1 = (u32)(g_NetAutoCheats >> 32);
		sysLogPrintf(LOG_NOTE, "NET: autostart: cheats %08x %08x", g_CheatsEnabledBank0, g_CheatsEnabledBank1);
	}

	if (g_NetAutoCoopStage > 0) {
		netAutoStartCoop();
		return;
	}

	if (g_NetAutoStage > 0) {
		g_MpSetup.stagenum = g_NetAutoStage;
	}

	if (g_NetAutoScenario >= 0) {
		g_MpSetup.scenario = g_NetAutoScenario;
		if (g_NetAutoScenario == MPSCENARIO_KINGOFTHEHILL) {
			// so a test sees the hill move
			g_MpSetup.options |= MPOPTION_KOH_MOBILEHILL;
			g_Vars.mphilltime = sysArgGetInt("--net-hilltime", g_Vars.mphilltime);
		}
	}

	if (sysArgCheck("--net-unarmed")) {
		// no guns on the map: everyone punches
		for (s32 i = 0; i < ARRAYCOUNT(g_MpSetup.weapons); ++i) {
			g_MpSetup.weapons[i] = MPWEAPON_NONE;
		}
		g_MpSetup.scorelimit = 100;
		g_MpSetup.teamscorelimit = 400;
	}

	if (g_NetAutoWeapon >= 0) {
		// everyone spawns with this weapon; no score limit
		g_MpSetup.options |= MPOPTION_SPAWNWITHWEAPON;
		g_MpSetup.weapons[0] = g_NetAutoWeapon;
		g_MpSetup.scorelimit = 100;
		g_MpSetup.teamscorelimit = 400;
	}

	if (g_NetAutoAimTest) {
		g_MpSetup.options |= MPOPTION_SPAWNWITHWEAPON;
		g_MpSetup.weapons[0] = MPWEAPON_CMP150;
		g_MpSetup.scorelimit = 100; // none: the test player would end the match early
		g_MpSetup.teamscorelimit = 400;
	}

	if (g_NetAutoSims >= 0 && g_NetAutoStarted <= 1) { // later rounds keep the host's setup
		g_MpSetup.chrslots &= MP_PLAYERSLOTS_MASK;
		const s32 profile = (g_NetAutoSimDiff >= 0 && g_NetAutoSimDiff < NUM_BOTDIFFS) ? g_NetAutoSimDiff : BOTDIFF_NORMAL;
		for (s32 i = 0; i < g_NetAutoSims; ++i) {
			mpCreateBotFromProfile(i, profile);
		}
	}

	if (g_NetAutoTeams) {
		// players against simulants
		g_MpSetup.options |= MPOPTION_TEAMSENABLED;
		for (s32 i = 0; i < MAX_PLAYERS; ++i) {
			g_PlayerConfigsArray[i].base.team = 0;
		}
		for (s32 i = 0; i < MAX_BOTS; ++i) {
			g_BotConfigsArray[i].base.team = (i & 1) ? 0 : 1;
		}
	}

	sysLogPrintf(LOG_NOTE, "NET: autostart: stage 0x%02x, scenario %u, chrslots 0x%04x",
		g_MpSetup.stagenum, g_MpSetup.scenario, g_MpSetup.chrslots);

	mpStartMatch();
	menuStop();
}

// with --net-rounds: once a match has ended on the host, skip its end screens and go back to the
// lobby, the same way closing them would (see menutick.c), so the next round can auto-start
static void netAutoTickReturnToLobby(void)
{
	static u32 endedtick = 0;

	if (g_NetMode != NETMODE_SERVER || g_NetAutoStarted == 0 || g_NetAutoStarted >= g_NetAutoRounds
			|| g_NetLocalClient->state != CLSTATE_LOBBY || g_StageNum == STAGE_CITRAINING || g_StageNum == STAGE_TITLE) {
		endedtick = 0;
		return;
	}

	if (!endedtick) {
		endedtick = g_NetTick;
		return;
	}

	if (g_NetTick - endedtick < 5 * 60) {
		return;
	}

	endedtick = 0;
	sysLogPrintf(LOG_NOTE, "NET: autostart: skipping the end screens, back to the lobby");

	menuStop();
	mpSetPaused(MPPAUSEMODE_UNPAUSED);
	g_Vars.mplayerisrunning = false;
	g_Vars.normmplayerisrunning = false;
	g_Vars.lvmpbotlevel = 0;
	titleSetNextStage(STAGE_CITRAINING);
	setNumPlayers(1);
	titleSetNextMode(TITLEMODE_SKIP);
	mainChangeToStage(STAGE_CITRAINING);
}

static void netAutoTickStart(void)
{
	netAutoTickReturnToLobby();

	if (g_NetMode != NETMODE_SERVER || g_NetAutoStartPlayers <= 0 || g_NetAutoStarted >= g_NetAutoRounds) {
		return;
	}

	if (g_NetLocalClient->state != CLSTATE_LOBBY || g_StageNum != STAGE_CITRAINING) {
		return;
	}

	s32 numready = 0;
	for (s32 i = 0; i < g_NetMaxClients; ++i) {
		if (g_NetClients[i].state >= CLSTATE_LOBBY) {
			++numready;
		}
	}

	if (numready < g_NetAutoStartPlayers) {
		g_NetAutoReadyTick = 0;
		return;
	}

	// give the clients a couple seconds to settle in
	if (!g_NetAutoReadyTick) {
		g_NetAutoReadyTick = g_NetTick + 120;
	} else if (g_NetTick >= g_NetAutoReadyTick) {
		++g_NetAutoStarted;
		g_NetAutoAborted = 0;
		g_NetAutoMatchTicks = 0;
		netAutoStartMatch();
	}
}

/* autoquit */

static u32 g_NetAutoFrames = 0;
static u32 g_NetAutoSlowFrames = 0;   // 30 ms or longer
static u32 g_NetAutoWorstFrameMs = 0;

static void netAutoTickQuit(void)
{
	if (g_NetLocalClient && g_NetLocalClient->state == CLSTATE_GAME) {
		++g_NetAutoGameTicks;
		++g_NetAutoMatchTicks;

		// frame times in game, to spot hitches
		static u64 lastframe = 0;
		const u64 now = sysGetMicroseconds();
		if (lastframe && g_NetAutoGameTicks > 1) {
			const u32 ms = (u32)((now - lastframe) / 1000);
			++g_NetAutoFrames;
			if (ms > g_NetAutoWorstFrameMs) {
				g_NetAutoWorstFrameMs = ms;
			}
			if (ms >= 30 && ++g_NetAutoSlowFrames <= 20) {
				sysLogPrintf(LOG_NOTE, "NET: slow frame: %u ms, %u ticks into the game", ms, g_NetAutoGameTicks);
			}
		}
		lastframe = now;
	}

	if (g_NetMode == NETMODE_SERVER && g_NetAutoAbortSecs > 0 && !g_NetAutoAborted
			&& g_NetAutoMatchTicks >= (u32)g_NetAutoAbortSecs * 60 && g_Vars.players[0]) {
		g_NetAutoAborted = 1;
		sysLogPrintf(LOG_NOTE, "NET: autoabort after %d seconds in game", g_NetAutoAbortSecs);
		g_Vars.players[0]->aborted = true; // the host's local player is always 0
		mainEndStage();
	}

	if (g_NetAutoQuitSecs <= 0) {
		return;
	}

	if (g_NetAutoGameTicks >= (u32)g_NetAutoQuitSecs * 60) {
		sysLogPrintf(LOG_NOTE, "NET: autoquit after %d seconds in game; sent %u bytes (%u/s), received %u bytes (%u/s)",
			g_NetAutoQuitSecs, netStatBytesSent(), netStatBytesSent() / g_NetAutoQuitSecs,
			netStatBytesReceived(), netStatBytesReceived() / g_NetAutoQuitSecs);
		netStatLogMessages(g_NetAutoQuitSecs);
		{
			extern s32 g_BgunNetHitSounds;
			sysLogPrintf(LOG_NOTE, "NET: hit sounds played from the victim's position: %d", g_BgunNetHitSounds);
		}
		sysLogPrintf(LOG_NOTE, "NET: footsteps played: %d (%d from our own body, should be 0)", g_FootstepsPlayed, g_FootstepsOwnBody);
		sysLogPrintf(LOG_NOTE, "NET: 3D audio: %u voice blocks rendered binaurally", g_MixerSpatialBlocks);
		if (g_NetMode == NETMODE_SERVER) {
			sysLogPrintf(LOG_NOTE, "NET: remote players' shots: firing in %u frames, %u hits (%.1f per 100 frames), lag compensation %s",
				g_NetLagFireFrames, g_NetLagHits, g_NetLagFireFrames ? 100.f * g_NetLagHits / g_NetLagFireFrames : 0.f,
				g_NetLagComp ? "on" : "off");
			if (g_NetLagMeasureCount) {
				char line[256];
				size_t len = 0;
				for (s32 k = 0; k < NETLAG_MEASURE_NUM; ++k) {
					len += snprintf(line + len, sizeof(line) - len, " %+.0f:%.1f", g_NetLagMeasureOfs[k], g_NetLagMeasureSum[k] / g_NetLagMeasureCount);
				}
				sysLogPrintf(LOG_NOTE, "NET: aim line to target, %u shots: %.1f units with no rewind; by ticks added to our rewind:%s",
					g_NetLagMeasureCount, g_NetLagMeasureNowSum / g_NetLagMeasureCount, line);
			}
			sysLogPrintf(LOG_NOTE, "NET: lag compensation: %u frames with remote shots, %u targets moved back, by %.0f ms and %.1f units on average",
				g_NetLagShotFrames, g_NetLagMovedTargets,
				g_NetLagMovedTargets ? g_NetLagRewindSum / g_NetLagMovedTargets * (1000.f / 60.f) : 0.f,
				g_NetLagMovedTargets ? g_NetLagShiftSum / g_NetLagMovedTargets : 0.f);
		}
		for (s32 i = 0; i < g_NetMaxClients; ++i) {
			if (g_NetClients[i].state >= CLSTATE_GAME && g_NetClients[i].id != 0) {
				sysLogPrintf(LOG_NOTE, "NET: client %u ping %u ms, loss %u%%", g_NetClients[i].id, g_NetClients[i].ping, g_NetClients[i].loss);
			}
		}
		sysLogPrintf(LOG_NOTE, "NET: muffling: %u line-of-sight tests, %u found the sound out of sight; %u voice blocks low passed",
			g_PsOcclusionTests, g_PsOccludedTests, g_MixerMuffledBlocks);
		sysLogPrintf(LOG_NOTE, "NET: final mix: %u samples out, limiter turned down %u, still clipped %u",
			g_MixerOutputSamples, g_MixerLimitedSamples, g_MixerClippedSamples);
		sysLogPrintf(LOG_NOTE, "NET: frames in game: %u, of which %u took 30 ms or longer; longest %u ms",
			g_NetAutoFrames, g_NetAutoSlowFrames, g_NetAutoWorstFrameMs);
		sysLogPrintf(LOG_NOTE, "NET: texture pack: %u images decoded in the background, slowest %u ms, %u draws with the original while waiting",
			g_TexpackDecoded, g_TexpackSlowestMs, g_TexpackWaitedFrames);
		if (g_Vars.mplayerisrunning) {
			// the scoreboard as this machine sees it, to compare host and clients
			for (s32 i = 0; i < g_MpNumChrs; ++i) {
				struct mpchrconfig *cfg = g_MpAllChrConfigPtrs[i];
				const s32 mpindex = func0f18d074(i);
				if (!cfg || mpindex < 0) {
					continue;
				}
				s32 score = 0, deaths = 0;
				scenarioCalculatePlayerScore(cfg, mpindex, &score, &deaths);
				char name[MAX_PLAYERNAME + 1];
				snprintf(name, sizeof(name), "%s", cfg->name);
				char *nl = strchr(name, '\n');
				if (nl) {
					*nl = '\0';
				}
				sysLogPrintf(LOG_NOTE, "NET: score: %-12s score %d deaths %d", name, score, deaths);
			}
		}
		if (g_NetDumpFile) {
			fclose(g_NetDumpFile);
			g_NetDumpFile = NULL;
		}
		netDisconnect();
		exit(0);
	}
}

/* state dump */

static void netAutoTickDump(void)
{
	if (!g_NetDumpFile || !g_NetLocalClient || g_NetLocalClient->state != CLSTATE_GAME) {
		return;
	}

	if (g_NetTick % g_NetDumpInterval) {
		return;
	}

	for (s32 i = 0; i < g_NumChrSlots; ++i) {
		struct chrdata *chr = &g_ChrSlots[i];
		struct prop *prop = chr->prop;
		if (chr->chrnum < 0 || !prop || !prop->syncid) {
			continue;
		}

		s32 weaponnum = -1;
		if (chr->weapons_held[HAND_RIGHT] && chr->weapons_held[HAND_RIGHT]->weapon) {
			weaponnum = chr->weapons_held[HAND_RIGHT]->weapon->weaponnum;
		}

		const s32 anim = chr->model ? modelGetAnimNum(chr->model) : -1;
		const f32 frame = chr->model ? modelGetCurAnimFrame(chr->model) : 0.f;

		fprintf(g_NetDumpFile, "%u,%u,%u,%.2f,%.2f,%.2f,%.4f,%d,%d,%.2f,%d,%.3f,%d,%d,%.2f\n",
			g_NetTick, prop->syncid, prop->type, prop->pos.x, prop->pos.y, prop->pos.z,
			chrGetInverseTheta(chr), chr->actiontype, anim, frame, chrIsDead(chr) ? 1 : 0,
			chr->damage, weaponnum, prop->rooms[0], (f64)sysGetMicroseconds() / 1000.0);
	}

	// guns lying in the world (dropped by chrs or placed by the stage), to catch
	// drops that only happen on one side; activeprops runs on into pausedprops
	for (struct prop *prop = g_Vars.activeprops; prop; prop = prop->next) {
		if (prop->type != PROPTYPE_WEAPON || !prop->syncid || !prop->weapon) {
			continue;
		}
		// which way it points: heading and pitch of its z axis, in the theta and frame columns
		const f32 *zaxis = prop->weapon->base.realrot[2];
		const f32 flat = sqrtf(zaxis[0] * zaxis[0] + zaxis[2] * zaxis[2]);
		fprintf(g_NetDumpFile, "%u,%u,%u,%.2f,%.2f,%.2f,%.4f,-1,-1,%.4f,0,0,%d,%d,%.2f\n",
			g_NetTick, prop->syncid, prop->type, prop->pos.x, prop->pos.y, prop->pos.z,
			atan2f(zaxis[0], zaxis[2]), atan2f(zaxis[1], flat),
			prop->weapon->weaponnum, prop->rooms[0], (f64)sysGetMicroseconds() / 1000.0);
	}

	fflush(g_NetDumpFile);
}

/* autokill: the host hits the guard nearest to a player every few seconds */

static void netAutoTickKill(void)
{
	static u32 nextkill = 0;
	static s32 victimplayer = 0;

	if (g_NetMode != NETMODE_SERVER || g_NetAutoKillSecs <= 0 || !g_NetLocalClient || g_NetLocalClient->state != CLSTATE_GAME) {
		return;
	}

	if (!nextkill) {
		nextkill = g_NetAutoGameTicks + 5 * 60;
	}
	if (g_NetAutoGameTicks < nextkill) {
		return;
	}
	nextkill = g_NetAutoGameTicks + (u32)g_NetAutoKillSecs * 60;

	// alternate between the players so drops land near each of them
	const s32 numplayers = PLAYERCOUNT();
	victimplayer = (victimplayer + 1) % (numplayers > 0 ? numplayers : 1);
	struct player *player = g_Vars.players[victimplayer];
	if (!player || !player->prop) {
		return;
	}

	struct chrdata *best = NULL;
	f32 bestdist = 0.f;
	for (s32 i = 0; i < g_NumChrSlots; ++i) {
		struct chrdata *chr = &g_ChrSlots[i];
		if (chr->chrnum < 0 || !chr->prop || !chr->model || chr->prop->type != PROPTYPE_CHR) {
			continue;
		}
		if (chrIsDead(chr) || chr->actiontype == ACT_DIE || chr->actiontype == ACT_DEAD
				|| chr->actiontype == ACT_DRUGGEDDROP || chr->actiontype == ACT_DRUGGEDKO) {
			continue;
		}
		const f32 dx = chr->prop->pos.x - player->prop->pos.x;
		const f32 dy = chr->prop->pos.y - player->prop->pos.y;
		const f32 dz = chr->prop->pos.z - player->prop->pos.z;
		const f32 dist = dx * dx + dy * dy + dz * dz;
		if (!best || dist < bestdist) {
			best = chr;
			bestdist = dist;
		}
	}

	if (!best) {
		return;
	}

	struct gset gset = { WEAPON_FALCON2, 0, 0, FUNC_PRIMARY };
	struct coord dir = {
		best->prop->pos.x - player->prop->pos.x,
		0.f,
		best->prop->pos.z - player->prop->pos.z,
	};

	if (g_NetAutoKo) {
		sysLogPrintf(LOG_NOTE, "NET: autokill: player %d knocks out chr %d (syncid %u)", victimplayer, best->chrnum, best->prop->syncid);
		chrKnockOut(best, 0.f, HITPART_TORSO, &gset);
	} else {
		sysLogPrintf(LOG_NOTE, "NET: autokill: player %d hits chr %d (syncid %u)", victimplayer, best->chrnum, best->prop->syncid);
		chrDamageByImpact(best, 50.f, &dir, &gset, player->prop, HITPART_TORSO);
	}
}

/* autocar: the host shoots every hovercar (cleaning bots, flying cars) once every few seconds */

static void netAutoTickCar(void)
{
	static u32 next = 0;

	if (g_NetMode != NETMODE_SERVER || g_NetAutoCarSecs <= 0 || !g_NetLocalClient || g_NetLocalClient->state != CLSTATE_GAME) {
		return;
	}
	if (!next) {
		next = g_NetAutoGameTicks + (u32)g_NetAutoCarSecs * 60;
	}
	if (g_NetAutoGameTicks < next) {
		return;
	}
	next = g_NetAutoGameTicks + (u32)g_NetAutoCarSecs * 60;

	s32 count = 0;
	for (s32 i = 0; i < g_Vars.maxprops; ++i) {
		struct prop *prop = &g_Vars.props[i];
		if (prop->type != PROPTYPE_OBJ || !prop->obj || prop->obj->type != OBJTYPE_HOVERCAR || !prop->syncid) {
			continue;
		}
		if (((struct hovercarobj *)prop->obj)->dead) {
			continue;
		}
		objDamage(prop->obj, 1.f, &prop->pos, WEAPON_FALCON2, g_Vars.currentplayernum); // one shot: 250 damage
		++count;
	}

	sysLogPrintf(LOG_NOTE, "NET: autocar: shot %d hovercar(s)", count);
}

/* autorobot: every few seconds the robots attack the player nearest to them */

static void netAutoTickRobot(void)
{
	static u32 next = 0;

	if (g_NetMode != NETMODE_SERVER || g_NetAutoRobotSecs <= 0 || !g_NetLocalClient || g_NetLocalClient->state != CLSTATE_GAME) {
		return;
	}
	if (!next) {
		next = g_NetAutoGameTicks + (u32)g_NetAutoRobotSecs * 60;
	}
	if (g_NetAutoGameTicks < next) {
		return;
	}
	next = g_NetAutoGameTicks + (u32)g_NetAutoRobotSecs * 60;

	for (s32 i = 0; i < g_NumChrSlots; ++i) {
		struct chrdata *chr = &g_ChrSlots[i];
		if (chr->chrnum < 0 || !chr->prop || !chr->model || !chr->unk348[0] || !chr->unk348[1]
				|| chr->actiontype == ACT_DIE || chr->actiontype == ACT_DEAD || chr->actiontype == ACT_ROBOTATTACK) {
			continue;
		}

		struct prop *best = NULL;
		f32 bestdist = 0.f;
		for (s32 p = 0; p < PLAYERCOUNT(); ++p) {
			struct prop *pp = g_Vars.players[p] ? g_Vars.players[p]->prop : NULL;
			if (!pp) {
				continue;
			}
			const f32 dx = pp->pos.x - chr->prop->pos.x, dz = pp->pos.z - chr->prop->pos.z;
			if (!best || dx * dx + dz * dz < bestdist) {
				best = pp;
				bestdist = dx * dx + dz * dz;
			}
		}
		if (!best) {
			continue;
		}

		chr->target = best - g_Vars.props;
		robotAttack(chr);
		sysLogPrintf(LOG_NOTE, "NET: autorobot: chr %d (syncid %u) attacks", chr->chrnum, chr->prop->syncid);
	}
}

/* autoanim: every few seconds the guards near a player reload or punch (the scripted
   animations that start part way in, stop at an end frame and blend in slowly) */

static void netAutoTickAnim(void)
{
	static u32 next = 0;
	static u32 round = 0;

	if (g_NetMode != NETMODE_SERVER || g_NetAutoAnimSecs <= 0 || !g_NetLocalClient || g_NetLocalClient->state != CLSTATE_GAME) {
		return;
	}
	if (!next) {
		next = g_NetAutoGameTicks + 4 * 60;
	}
	if (g_NetAutoGameTicks < next) {
		return;
	}
	next = g_NetAutoGameTicks + (u32)g_NetAutoAnimSecs * 60;
	++round;

	// a reload (as the AI lists play it), or one of the human punches (as chrTryPunch does)
	static const s16 punches[] = { 0x027c, 0x027e, 0x0212, 0x020e };
	static const f32 punchends[] = { 60, 48, 64, 53 };
	const s32 p = round % ARRAYCOUNT(punches);
	const bool reload = (round & 1) != 0;
	s32 count = 0;

	for (s32 i = 0; i < g_NumChrSlots; ++i) {
		struct chrdata *chr = &g_ChrSlots[i];
		if (chr->chrnum < 0 || !chr->prop || !chr->model || chr->prop->type != PROPTYPE_CHR || chr->aibot) {
			continue;
		}
		if (chrIsDead(chr) || chr->actiontype == ACT_DIE || chr->actiontype == ACT_DEAD) {
			continue;
		}
		bool near = false;
		for (s32 j = 0; j < PLAYERCOUNT(); ++j) {
			struct player *player = g_Vars.players[j];
			if (player && player->prop) {
				const f32 dx = chr->prop->pos.x - player->prop->pos.x;
				const f32 dz = chr->prop->pos.z - player->prop->pos.z;
				if (dx * dx + dz * dz < 3000.f * 3000.f) {
					near = true;
				}
			}
		}
		if (!near) {
			continue;
		}
		const bool ok = reload
			? chrTryStartAnim(chr, ANIM_RELOAD_0209, 0, -1, CHRANIMFLAG_SLOWUPDATE, 16, 2)
			: chrTryStartAnim(chr, punches[p], 10, punchends[p], (round & 2) ? CHRANIMFLAG_FLIP : 0, 16, 0.85f);
		if (ok) {
			++count;
		}
	}

	sysLogPrintf(LOG_NOTE, "NET: autoanim: %d guard(s) %s", count, reload ? "reload" : "punch");
}

/* antikill: the host kills every counter-operative every few seconds, so they take over new guards */

static void netAutoTickAntiKill(void)
{
	static u32 nextkill = 0;

	if (g_NetMode != NETMODE_SERVER || g_NetAutoAntiKillSecs <= 0 || (g_Vars.antiplayernum < 0 && g_Vars.coopplayernum < 0)
			|| !g_NetLocalClient || g_NetLocalClient->state != CLSTATE_GAME || g_Vars.tickmode != TICKMODE_NORMAL) {
		return;
	}

	if (!nextkill) {
		nextkill = g_NetAutoGameTicks + (u32)g_NetAutoAntiKillSecs * 60;
	}
	if (g_NetAutoGameTicks < nextkill) {
		return;
	}
	nextkill = g_NetAutoGameTicks + (u32)g_NetAutoAntiKillSecs * 60;

	const s32 prevplayernum = g_Vars.currentplayernum;
	for (s32 p = 0; p < MAX_PLAYERS; ++p) {
		struct player *pl = g_Vars.players[p];
		if (pl && pl != g_Vars.bond && pl->prop && !pl->isdead) {
			sysLogPrintf(LOG_NOTE, "NET: antikill: killing player %d", p);
			setCurrentPlayerNum(p);
			playerDieByShooter(g_Vars.bondplayernum, true);
		}
	}
	setCurrentPlayerNum(prevplayernum);
}

/* bondkill: the host's own player (Joanna) is killed by a buddy every few seconds */

static void netAutoTickBondKill(void)
{
	static u32 nextkill = 0;

	if (g_NetMode != NETMODE_SERVER || g_NetAutoBondKillSecs <= 0 || (g_Vars.antiplayernum < 0 && g_Vars.coopplayernum < 0)
			|| !g_NetLocalClient || g_NetLocalClient->state != CLSTATE_GAME || g_Vars.tickmode != TICKMODE_NORMAL) {
		return;
	}

	if (!nextkill) {
		nextkill = g_NetAutoGameTicks + (u32)g_NetAutoBondKillSecs * 60;
	}
	if (g_NetAutoGameTicks < nextkill) {
		return;
	}
	nextkill = g_NetAutoGameTicks + (u32)g_NetAutoBondKillSecs * 60;

	s32 shooter = -1;
	for (s32 p = 0; p < MAX_PLAYERS; ++p) {
		struct player *pl = g_Vars.players[p];
		if (pl && pl != g_Vars.bond && pl->prop && !pl->isdead) {
			shooter = p;
			break;
		}
	}

	if (shooter >= 0 && g_Vars.bond && g_Vars.bond->prop && !g_Vars.bond->isdead) {
		const s32 prevplayernum = g_Vars.currentplayernum;
		sysLogPrintf(LOG_NOTE, "NET: bondkill: player %d kills player %d", shooter, g_Vars.bondplayernum);
		setCurrentPlayerNum(g_Vars.bondplayernum);
		playerDieByShooter(shooter, true);
		setCurrentPlayerNum(prevplayernum);
	}
}

/* autoalarm: exercise the mission state sync */

static void netAutoTickAlarm(void)
{
	static s32 phase = 0;

	if (g_NetMode != NETMODE_SERVER || g_NetAutoAlarmSecs <= 0 || !g_NetLocalClient || g_NetLocalClient->state != CLSTATE_GAME) {
		return;
	}

	if (phase == 0 && g_NetAutoGameTicks >= (u32)g_NetAutoAlarmSecs * 60) {
		phase = 1;
		sysLogPrintf(LOG_NOTE, "NET: autoalarm: alarm on, countdown 60 s");
		alarmActivate();
		countdownTimerSetValue60(60 * 60);
		countdownTimerSetVisible(COUNTDOWNTIMERREASON_AI, true);
		countdownTimerSetRunning(true);
	} else if (phase == 1 && g_NetAutoGameTicks >= (u32)g_NetAutoAlarmSecs * 120) {
		phase = 2;
		sysLogPrintf(LOG_NOTE, "NET: autoalarm: alarm off, countdown hidden at %.0f s", countdownTimerGetValue60() / 60.f);
		alarmDeactivate();
		countdownTimerSetRunning(false);
		countdownTimerSetVisible(COUNTDOWNTIMERREASON_AI, false);
	}
}

/* breakglass: is broken glass the same everywhere, also for a late joiner */

static void netAutoTickGlass(void)
{
	static s32 broke = 0;
	static s32 prevwhole = -1;

	if (g_NetAutoBreakGlassSecs <= 0 || !g_NetLocalClient || g_NetLocalClient->state != CLSTATE_GAME
			|| g_Vars.tickmode != TICKMODE_NORMAL || g_Vars.lvframenum < 60) {
		return;
	}

	const bool breaknow = g_NetMode == NETMODE_SERVER && !broke && g_NetAutoGameTicks >= (u32)g_NetAutoBreakGlassSecs * 60;
	s32 whole = 0;

	for (s32 i = 0; i < g_Vars.maxprops; ++i) {
		struct prop *prop = &g_Vars.props[i];
		if (prop->type != PROPTYPE_OBJ || !prop->obj || !prop->syncid
				|| (prop->obj->type != OBJTYPE_GLASS && prop->obj->type != OBJTYPE_TINTEDGLASS)
				|| (prop->obj->hidden & (OBJHFLAG_DELETING | OBJHFLAG_GONE))) {
			continue;
		}
		if (breaknow) {
			objDamage(prop->obj, 1000.f, &prop->pos, WEAPON_FALCON2, 0);
		}
		if (!(prop->obj->hidden & OBJHFLAG_DELETING)) {
			++whole;
		}
	}

	if (breaknow) {
		broke = 1;
	}

	if (whole != prevwhole) {
		prevwhole = whole;
		sysLogPrintf(LOG_NOTE, "NET: glass: %d pane(s) whole", whole);
	}
}

// --net-altfire: keep the local player's gun on its secondary function.
// --net-weapon: log when anyone's cloak goes up or down, to compare between copies.
static void netAutoTickWeaponTest(void)
{
	if (!g_NetLocalClient || g_NetLocalClient->state < CLSTATE_GAME || !g_Vars.normmplayerisrunning
			|| g_Vars.tickmode != TICKMODE_NORMAL) {
		return;
	}

	if (g_NetAutoAltFire && g_Vars.players[0] && g_Vars.players[0]->prop && !g_Vars.players[0]->isdead
			&& (g_NetTick % 30) == 0) {
		const s32 prevplayernum = g_Vars.currentplayernum;
		setCurrentPlayerNum(0);
		if (!bgunIsUsingSecondaryFunction()) {
			bgunConsiderToggleGunFunction(0, false, false, true);
		}
		setCurrentPlayerNum(prevplayernum);
	}

	if (g_NetAutoWeapon >= 0) {
		static u8 cloaked[MAX_PLAYERS];
		for (s32 i = 0; i < PLAYERCOUNT() && i < MAX_PLAYERS; ++i) {
			const struct player *pl = g_Vars.players[i];
			if (!pl || !pl->prop || !pl->prop->chr) {
				continue;
			}
			const u8 now = (pl->prop->chr->hidden & CHRHFLAG_CLOAKED) != 0;
			if (now != cloaked[i]) {
				cloaked[i] = now;
				sysLogPrintf(LOG_NOTE, "NET: cloak: prop %u %s at %.0f s", pl->prop->syncid, now ? "on" : "off",
					(f64)netchrClock() / 60.0);
			}
		}
	}
}

void netAutoTick(void)
{
	netAutoTickWeaponTest();
	netAutoTickStart();
	netAutoTickDump();
	netAutoTickKill();
	netAutoTickCar();
	netAutoTickRobot();
	netAutoTickAntiKill();
	netAutoTickAnim();
	netAutoTickBondKill();
	netAutoTickAlarm();
	netAutoTickGlass();
	netAutoTickQuit();

	// --net-hudtest: say something and (client) mark ready a few seconds after getting into the
	// lobby, and again in the match, so screenshots show the player list and the chat
	if (g_NetAutoHudTest && g_NetLocalClient && g_NetLocalClient->state >= CLSTATE_LOBBY) {
		static u32 lobbyticks = 0;
		static s32 saidingame = 0;
		if (g_NetLocalClient->state == CLSTATE_LOBBY) {
			++lobbyticks;
			if (lobbyticks == 180) {
				netChat(NULL, g_NetMode == NETMODE_SERVER ? "host here, starting soon" : "hello from the client");
				if (g_NetMode == NETMODE_CLIENT) {
					u8 data[8];
					struct netbuf buf = { NULL };
					buf.data = data;
					buf.size = sizeof(data);
					nethudReadyWrite(&buf, 1);
					netSend(NULL, &buf, true, NETCHAN_CONTROL);
				}
			}
		} else if (!saidingame && g_NetAutoGameTicks > 300) {
			saidingame = 1;
			netChat(NULL, g_NetMode == NETMODE_SERVER ? "gl hf" : "this is a longer chat line to see how the window wraps text");
		}
	}

	// keep the hit marker up (alternating hit / kill every 2 s) so screenshots catch it
	if (g_NetAutoHudTest && g_NetLocalClient && g_NetLocalClient->state == CLSTATE_GAME && g_NetLocalClient->player) {
		g_NetLocalClient->player->hitmarktime60 = 30;
		g_NetLocalClient->player->hitmarkkill = (g_NetAutoGameTicks / 120) & 1;
	}
}

/* autopilot */

static u32 netAutopilotRand(void)
{
	// xorshift32
	u32 x = g_NetAutopilotSeed;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	g_NetAutopilotSeed = x;
	return x;
}

s32 netAutopilotRead(s32 idx, OSContPad *pad)
{
	static s32 action = 0;
	static u32 nextchange = 0;
	static s32 firing = 0;

	if (!g_NetAutopilot || idx != 0 || !g_NetMode || !g_NetLocalClient || g_NetLocalClient->state != CLSTATE_GAME) {
		return false;
	}

	if (g_NetTick >= nextchange) {
		// pick a new thing to do every 0.5-1.5 seconds
		action = netAutopilotRand() % 8;
		firing = (netAutopilotRand() % 100) < 35;
		nextchange = g_NetTick + 30 + netAutopilotRand() % 60;
	}

	pad->button = 0;
	pad->stick_x = 0;
	pad->stick_y = 0;
	pad->rstick_x = 0;
	pad->rstick_y = 0;

	switch (action) {
		case 0: case 1: case 2: pad->stick_y = 100; break; // forward
		case 3: pad->stick_y = 100; pad->stick_x = 50; break; // forward and turn right
		case 4: pad->stick_y = 100; pad->stick_x = -50; break; // forward and turn left
		case 5: pad->stick_x = 80; break; // turn right
		case 6: pad->button |= R_CBUTTONS; pad->stick_y = 60; break; // strafe
		case 7: pad->stick_y = -80; break; // back up
	}

	if (g_NetAutoAltFire) {
		pad->button |= R_TRIG; // aim mode, for alt functions that need it (FarSight target locator)
	}

	if (firing) {
		pad->button |= Z_TRIG;
	}

	if (g_NetAutoAimTest && g_NetMode == NETMODE_SERVER && g_NetAutoSims == 0) {
		// no simulants: be the moving target. Walk up to the other player, then strafe in front of them
		struct player *pl = g_Vars.players[0];
		struct player *other = PLAYERCOUNT() > 1 ? g_Vars.players[1] : NULL;
		if (pl && pl->prop && other && other->prop) {
			const f32 dx = other->prop->pos.x - pl->prop->pos.x;
			const f32 dz = other->prop->pos.z - pl->prop->pos.z;
			f32 theta = 360.f - atan2f(dx, dz) * (180.f / 3.14159265f);
			while (theta >= 360.f) theta -= 360.f;
			while (theta < 0.f) theta += 360.f;
			pl->vv_theta = theta;
			pl->vv_verta = 0.f;
			pad->stick_x = 0;
			pad->button &= ~(R_CBUTTONS | L_CBUTTONS | Z_TRIG);
			if (dx * dx + dz * dz > 600.f * 600.f) {
				pad->stick_y = 100;
			} else {
				pad->stick_y = 0;
				pad->button |= ((g_NetTick / 50) & 1) ? R_CBUTTONS : L_CBUTTONS;
			}
		}
	}

	if (g_NetAutoAimTest && g_NetMode == NETMODE_CLIENT) {
		// wander until a character is in sight; then stand, strafe a little, and keep the
		// sights on it where it is drawn
		struct player *pl = g_Vars.players[0];
		// (let go now and then: the game waits for a release after a respawn)
		if ((g_NetTick % 90) >= 4) {
			pad->button |= Z_TRIG;
		} else {
			pad->button &= ~Z_TRIG;
		}

		if (pl && pl->prop) {
			struct chrdata *best = NULL;
			f32 bestdist = 2500.f * 2500.f;
			for (s32 i = 0; i < g_NumChrSlots; ++i) {
				struct chrdata *chr = &g_ChrSlots[i];
				if (chr->chrnum < 0 || !chr->prop || !chr->model || chr->prop == pl->prop
						|| chrIsDead(chr) || chr->actiontype == ACT_DIE || chr->actiontype == ACT_DEAD) {
					continue;
				}
				const f32 dx = chr->prop->pos.x - pl->cam_pos.x;
				const f32 dy = chr->prop->pos.y - pl->cam_pos.y;
				const f32 dz = chr->prop->pos.z - pl->cam_pos.z;
				const f32 dist = dx * dx + dy * dy + dz * dz;
				if (dist < bestdist && dist > 150.f * 150.f && psGetOcclusion(&chr->prop->pos, chr->prop->rooms) == 0.f) {
					best = chr;
					bestdist = dist;
				}
			}
			if (!best) {
				pl->vv_verta = 0.f; // look level while wandering
			} else {
				pad->stick_x = 0;
				pad->stick_y = 0;
				pad->button &= ~(R_CBUTTONS | L_CBUTTONS);
				pad->button |= ((g_NetTick / 45) & 1) ? R_CBUTTONS : L_CBUTTONS;
				const f32 dx = best->prop->pos.x - pl->cam_pos.x;
				const f32 dy = best->prop->pos.y - pl->cam_pos.y;
				const f32 dz = best->prop->pos.z - pl->cam_pos.z;
				f32 theta = 360.f - atan2f(dx, dz) * (180.f / 3.14159265f);
				while (theta >= 360.f) theta -= 360.f;
				while (theta < 0.f) theta += 360.f;
				pl->vv_theta = theta;
				pl->vv_verta = atan2f(dy, sqrtf(dx * dx + dz * dz)) * (180.f / 3.14159265f);
			}
		}
	}

	// open doors and respawn
	if ((g_NetTick % 120) < 4) {
		pad->button |= B_BUTTON;
	}

	// jump now and then (the jump button is an extended button; see BUTTON_JUMP)
	if ((g_NetTick % 150) >= 60 && (g_NetTick % 150) < 63) {
		pad->button |= CONT_1000;
	}

	return true;
}

/* network condition simulation */

#define NETSIM_QUEUE_SIZE 2048

struct netsimpacket {
	u64 due;
	ENetHost *host;
	ENetPeer *peer;
	ENetPacket *pkt;
	u8 chan;
};

static struct netsimpacket g_NetSimQueue[NETSIM_QUEUE_SIZE];
static u32 g_NetSimHead = 0; // next to send
static u32 g_NetSimTail = 0; // next free slot
static u64 g_NetSimLastDue = 0;

static inline void netSimRelease(ENetPacket *pkt)
{
	if (pkt && pkt->referenceCount == 0) {
		enet_packet_destroy(pkt);
	}
}

static inline void netSimSendNow(ENetHost *host, ENetPeer *peer, u8 chan, ENetPacket *pkt)
{
	if (peer) {
		if (enet_peer_send(peer, chan, pkt) < 0) {
			netSimRelease(pkt);
		}
	} else {
		enet_host_broadcast(host, chan, pkt);
	}
}

void netSimSend(ENetHost *host, ENetPeer *peer, u8 chan, ENetPacket *pkt, s32 reliable)
{
	if (!reliable && g_NetSimLoss && (u32)(rand() % 100) < g_NetSimLoss) {
		netSimRelease(pkt);
		return;
	}

	if (!g_NetSimLag && !g_NetSimJitter) {
		netSimSendNow(host, peer, chan, pkt);
		return;
	}

	const u32 next = (g_NetSimTail + 1) % NETSIM_QUEUE_SIZE;
	if (next == g_NetSimHead) {
		// queue full, just send it
		netSimSendNow(host, peer, chan, pkt);
		return;
	}

	u64 due = sysGetMicroseconds() + (u64)g_NetSimLag * 1000;
	if (g_NetSimJitter) {
		due += (u64)(rand() % (g_NetSimJitter + 1)) * 1000;
	}
	// keep packets in order, otherwise reliable messages would arrive out of order
	// and unreliable ones would get dropped as stale by enet
	if (due < g_NetSimLastDue) {
		due = g_NetSimLastDue;
	}
	g_NetSimLastDue = due;

	struct netsimpacket *sp = &g_NetSimQueue[g_NetSimTail];
	sp->due = due;
	sp->host = host;
	sp->peer = peer;
	sp->pkt = pkt;
	sp->chan = chan;
	g_NetSimTail = next;
}

void netSimFlush(void)
{
	const u64 now = sysGetMicroseconds();
	while (g_NetSimHead != g_NetSimTail) {
		struct netsimpacket *sp = &g_NetSimQueue[g_NetSimHead];
		if (sp->due > now) {
			break;
		}
		if (sp->peer && enet_peer_get_state(sp->peer) != ENET_PEER_STATE_CONNECTED) {
			netSimRelease(sp->pkt);
		} else {
			netSimSendNow(sp->host, sp->peer, sp->chan, sp->pkt);
		}
		g_NetSimHead = (g_NetSimHead + 1) % NETSIM_QUEUE_SIZE;
	}
}

void netSimClear(void)
{
	while (g_NetSimHead != g_NetSimTail) {
		netSimRelease(g_NetSimQueue[g_NetSimHead].pkt);
		g_NetSimHead = (g_NetSimHead + 1) % NETSIM_QUEUE_SIZE;
	}
	g_NetSimLastDue = 0;
}
