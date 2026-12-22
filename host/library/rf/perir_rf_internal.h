/* SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0 */
/* libperir RF layer internals shared by perir_rf.c and perir_noos_platform.c. */
#ifndef PERIR_RF_INTERNAL_H
#define PERIR_RF_INTERNAL_H

#include "perir_rf.h"
#include "perir_regs.h"

struct ad9361_rf_phy;

struct perir_rf {
    struct perir_rf_io io;
    struct ad9361_rf_phy *phy;
    uint32_t queue[1u << PERIR_SPI_FIFO_LOG2_DEPTH];   /* SPI_CMD words not yet sent */
    size_t nq;
    uint64_t pending_delay_us;                          /* DELAY time in the queue */
    int32_t sticky_err;                                 /* first error since the call began */
};

/* the device whose RF call is running on this thread (for the context-free no-OS hooks) */
extern _Thread_local struct perir_rf *perir_rf_current;

int32_t perir_rf_flush(struct perir_rf *rf);

#endif
