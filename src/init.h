// Copyright (c) 2009-2010 Satoshi Nakamoto
// Copyright (c) 2009-2014 The Bitcoin Core developers
// Copyright (c) 2026 The Ycash developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://www.opensource.org/licenses/mit-license.php .

#ifndef BITCOIN_INIT_H
#define BITCOIN_INIT_H

#include <string>

#include <tracing.h>

class CScheduler;
class CWallet;

namespace Consensus
{
struct Params;
} // namespace Consensus

namespace boost
{
class thread_group;
} // namespace boost

extern TracingHandle* pTracingHandle;

void StartShutdown();
bool ShutdownRequested();
/** Interrupt threads */
void Interrupt(boost::thread_group& threadGroup);
void Shutdown();
//!Initialize the logging infrastructure
void InitLogging();
//!Parameter interaction: change current parameters depending on various rules
void InitParameterInteraction();
bool AppInit2(boost::thread_group& threadGroup, CScheduler& scheduler);
/** The PQREADY schedule rules AppInit2 applies to the final upgrade schedule (doc/pqready.md, "Schedules"):
 *  the start-up error text, or an empty string when the schedule is accepted. */
std::string PQReadyScheduleError(const Consensus::Params& consensus);

/** The help message mode determines what help message to show */
enum HelpMessageMode {
    HMM_BITCOIND
};

/** Help for options shared between UI and daemon (for -help) */
std::string HelpMessage(HelpMessageMode mode);

#endif // BITCOIN_INIT_H
