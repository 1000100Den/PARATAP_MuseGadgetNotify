/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

/*
 * Stage B diagnostics for PARATAP_MuseGadgetNotify: a standing
 * POST /chat/subscribe on Link's Noise session, opened through the daemon
 * request calls (noise_ctrl_req_*), that watches the stream for
 * approvals.snapshot events and logs, under the DIAG tag, each event's name
 * and the snapshot's approval counts (total / status "pending"). Approval
 * ids and text are never stored or logged. The reply is scanned as it
 * streams: a snapshot line can exceed 17 KB, so no line is ever buffered.
 */
#pragma once

#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

#if CONFIG_HOMEHUB_DAEMON_REQUESTS

/* Starts the watch task (once). Call after noise_ctrl_init(): the task
 * opens the subscription when the control session is up and reopens it a
 * few seconds after it ends, so each (re)open's opening snapshot is itself
 * a measurement. */
void approval_watch_start(void);

#else

static inline void approval_watch_start(void) {}

#endif

#ifdef __cplusplus
}
#endif
