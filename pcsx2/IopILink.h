// SPDX-FileCopyrightText: 2026 Litsx2 Contributors
// SPDX-License-Identifier: GPL-3.0+

#pragma once

// HLE implementation of the PS2 IOP `ilink` module (sce1394*).
//
// The real PS2 i.Link adapter is an IEEE 1394 controller with no memory of its
// own: games such as Time Crisis 2/3 and Age of Empires II load Sony's ilink.irx
// and ilsock.irx modules, which call into the sce1394 API. This HLE answers
// those calls and carries the 1394 transactions over UDP between two emulator
// instances, so a game that expects an i.Link cable sees a two-node bus.
//
// The transport is deliberately small: a fixed header, little-endian fields,
// and a memory-like transaction model. Incoming writes are kept in a per-node
// address map and can be read back by the peer; reads of the configuration ROM
// are answered from the local configuration ROM. Settings live in
// [EmuCore/iLink] (see Config.h).

namespace R3000A
{
	namespace ilink
	{
		/// Drops all HLE state and closes the UDP socket. Call when a VM stops.
		void Shutdown();

		/// Resets transaction/event state for a new VM run. Keeps the settings
		/// lookup lazy: the socket opens on the first sce1394 call.
		void Reset();
		int sce1394SetupModule_HLE();
		int sce1394ReleaseModule_HLE();
		int sce1394Initialize_HLE();
		int sce1394Destroy_HLE();
		int sce1394Debug_HLE();
		int sce1394ConfGet_HLE();
		int sce1394ConfSet_HLE();
		int sce1394ChangeThreadPriority_HLE();
		int sce1394UnitAdd_HLE();
		int sce1394UnitDelete_HLE();
		int sce1394GenerateCrc32_HLE();
		int sce1394GenerateCrc16_HLE();
		int sce1394ValidateCrc16_HLE();
		int sce1394SbControl_HLE();
		int sce1394SbEnable_HLE();
		int sce1394SbDisable_HLE();
		int sce1394SbReset_HLE();
		int sce1394SbEui64_HLE();
		int sce1394SbNodeId_HLE();
		int sce1394SbNodeCount_HLE();
		int sce1394SbSelfId_HLE();
		int sce1394SbGenNumber_HLE();
		int sce1394SbPhyPacket_HLE();
		int sce1394SbCycleTime_HLE();
		int sce1394EvAlloc_HLE();
		int sce1394EvFree_HLE();
		int sce1394EvWait_HLE();
		int sce1394EvPoll_HLE();
		int sce1394PbAlloc_HLE();
		int sce1394PbFree_HLE();
		int sce1394PbGet_HLE();
		int sce1394PbSet_HLE();
		int sce1394TrDataInd_HLE();
		int sce1394TrDataUnInd_HLE();
		int sce1394TrAlloc_HLE();
		int sce1394TrFree_HLE();
		int sce1394TrGet_HLE();
		int sce1394TrSet_HLE();
		int sce1394TrWrite_HLE();
		int sce1394TrWriteV_HLE();
		int sce1394TrRead_HLE();
		int sce1394TrReadV_HLE();
		int sce1394TrLock_HLE();
		int sce1394CrEui64_HLE();
		int sce1394CrGenNumber_HLE();
		int sce1394CrMaxRec_HLE();
		int sce1394CrMaxSpeed_HLE();
		int sce1394CrRead_HLE();
		int sce1394CrCapability_HLE();
		int sce1394CrFindNode_HLE();
		int sce1394CrFindUnit_HLE();
		int sce1394CrInvalidate_HLE();
	}
}
