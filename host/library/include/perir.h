/* SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0 */
/*
 * libperir: the PeriR host library, one C ABI for every transport (PCIe on the CM4, USB
 * through the FT2232HL on Linux and Windows). Contract: docs/host-api.md. SoapyPeriR, the
 * Python binding and every application use only this header (AGENTS.md rule 12).
 *
 * Conventions: frequencies, rates and bandwidths in Hz / samples per second (double), gains
 * in dB, timeouts in microseconds (negative = poll once, 0 = do not wait). Every call returns
 * PERIR_OK (0) or a negative perir_status. A perir_device is thread-safe for control calls; a
 * perir_stream is not (one reader thread, one writer thread).
 */
#ifndef PERIR_H
#define PERIR_H

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#  if defined(PERIR_BUILDING_LIBRARY)
#    define PERIR_API __declspec(dllexport)
#  else
#    define PERIR_API __declspec(dllimport)
#  endif
#else
#  define PERIR_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define PERIR_API_VERSION 0x00010002u  /* major.minor of this library API (not the FPGA map) */

typedef struct perir_device perir_device;  /* opaque */
typedef struct perir_stream perir_stream;  /* opaque */
typedef int32_t perir_status;

/* errors (docs/host-api.md section 7) */
#define PERIR_OK             0
#define PERIR_E_UNSUPPORTED (-1)
#define PERIR_E_RANGE       (-2)
#define PERIR_E_BUSY        (-3)
#define PERIR_E_NOT_OWNER   (-4)
#define PERIR_E_TIMEOUT     (-5)
#define PERIR_E_IO          (-6)
#define PERIR_E_PROTOCOL    (-7)
#define PERIR_E_VERSION     (-8)
#define PERIR_E_OVERFLOW    (-9)
#define PERIR_E_UNDERRUN    (-10)
#define PERIR_E_NO_DEVICE   (-11)
#define PERIR_E_STATE       (-12)

typedef enum { PERIR_TRANSPORT_PCIE = 1, PERIR_TRANSPORT_USB = 2 } perir_transport;
typedef enum { PERIR_FMT_CS8 = 1, PERIR_FMT_CS16 = 2, PERIR_FMT_CF32 = 3 } perir_format;
typedef enum { PERIR_DIR_RX = 1, PERIR_DIR_TX = 2 } perir_dir;

/* stream flags: block header FLAGS (docs/data_formats.md 2.2) and write flags */
#define PERIR_STREAM_DISCONT   0x01u
#define PERIR_STREAM_FIRST     0x02u
#define PERIR_STREAM_LAST      0x04u
#define PERIR_STREAM_PARTIAL   0x08u
#define PERIR_STREAM_END_BURST PERIR_STREAM_LAST   /* perir_stream_write: end the TX burst */

/* RX gain-control modes (perir_set_gain_mode), the AD9364 modes */
#define PERIR_GAIN_MANUAL    0
#define PERIR_GAIN_AGC_FAST  1
#define PERIR_GAIN_AGC_SLOW  2
/* Slow AGC that changes the gain only when perir_gain_update asks for it. PERIR_E_UNSUPPORTED when
 * the FPGA image has no gain-update output (perir_caps.caps_bits, PERIR_CAP_GAIN_UPDATE). */
#define PERIR_GAIN_AGC_HYBRID 3

/* perir_caps.caps_bits: the FPGA image drives AD9364 CTRL_IN2, so hybrid AGC can be used */
#define PERIR_CAP_GAIN_UPDATE 0x00000200u

PERIR_API const char *perir_strerror(perir_status status);
PERIR_API uint32_t perir_api_version(void);

/* ---------------------------------------------------------------- enumeration and open */
typedef struct {
    perir_transport transport;
    char     uri[128];          /* "pcie:<index>" or "usb:<serial>" */
    char     description[128];
    char     serial[64];
    uint32_t fpga_version;      /* SYS.VERSION, 0 if not readable without opening */
} perir_device_info;

PERIR_API perir_status perir_enumerate(perir_device_info *list, size_t cap, size_t *count);
PERIR_API perir_status perir_open(const char *uri, perir_device **dev);  /* does not acquire */
PERIR_API perir_status perir_close(perir_device *dev);                   /* releases, stops streams */

/* ---------------------------------------------------------------- capabilities */
typedef struct {
    perir_transport transport;
    uint32_t caps_bits;               /* CAPS register */
    double   rx_rate_min, rx_rate_max;
    double   tx_rate_min, tx_rate_max;
    double   rx_freq_min, rx_freq_max;
    double   tx_freq_min, tx_freq_max;
    double   bw_min, bw_max;
    uint32_t formats;                 /* bit (1 << perir_format) per streamable format */
    perir_format native_format;       /* PERIR_FMT_CS16 */
    double   native_full_scale;       /* 32768.0 */
    uint32_t mtu_samples;
    uint32_t full_duplex;
    uint32_t direct_buffers;          /* PCIe only */
    uint32_t has_time;                /* 0 */
    double   usb_budget_bytes_per_s;  /* USB: shared FT245 budget; 0 on PCIe */
    double   usb_budget_free_bytes_per_s; /* USB: budget not taken by open streams */
} perir_caps;

PERIR_API perir_status perir_get_caps(perir_device *dev, perir_caps *out);

/* ---------------------------------------------------------------- ownership and RF */
PERIR_API perir_status perir_acquire(perir_device *dev, int force);   /* force: PCIe only */
PERIR_API perir_status perir_release(perir_device *dev);
PERIR_API perir_status perir_get_owner(perir_device *dev, int *owner_is_me, int *owner_transport);

PERIR_API perir_status perir_rf_init(perir_device *dev);
PERIR_API perir_status perir_set_frequency(perir_device *dev, perir_dir d, double hz);
PERIR_API perir_status perir_get_frequency(perir_device *dev, perir_dir d, double *hz);
PERIR_API perir_status perir_set_sample_rate(perir_device *dev, perir_dir d, double sps, double *applied);
PERIR_API perir_status perir_get_sample_rate(perir_device *dev, perir_dir d, double *sps);
PERIR_API perir_status perir_set_bandwidth(perir_device *dev, perir_dir d, double hz, double *applied);
PERIR_API perir_status perir_get_bandwidth(perir_device *dev, perir_dir d, double *hz);
/* RX gain: the maximum depends on the RX frequency (73, 71 or 62 dB, perir_get_gain_range); a
 * larger value returns PERIR_E_RANGE and changes nothing. Tuning to a band with a lower maximum
 * lowers a larger manual gain to that maximum; tuning back does not raise it again. */
PERIR_API perir_status perir_set_gain(perir_device *dev, perir_dir d, double db, double *applied);
PERIR_API perir_status perir_get_gain(perir_device *dev, perir_dir d, double *db);
/* Range of perir_set_gain, RX at the current RX frequency; needs perir_rf_init. min, max and step
 * may each be NULL. Since API version 1.1. */
PERIR_API perir_status perir_get_gain_range(perir_device *dev, perir_dir d, double *min, double *max, double *step);
PERIR_API perir_status perir_set_gain_mode(perir_device *dev, int mode);   /* PERIR_GAIN_* */
PERIR_API perir_status perir_get_gain_mode(perir_device *dev, int *mode);
/* Hybrid AGC: let the AGC make one gain change now, from its last power measurement (a pulse on
 * AD9364 CTRL_IN2). One call moves the gain by one AGC step or not at all, and nothing else
 * moves it in this mode. PERIR_E_STATE in any other gain mode. A call within 8 us of the last
 * one has no effect of its own. Since API version 1.2. */
PERIR_API perir_status perir_gain_update(perir_device *dev);

typedef struct {
    int      owner_transport;        /* 0 none, 1 PCIe, 2 USB */
    int      owner_is_me;
    uint32_t status_bits;            /* SYS.STATUS (MMCM, RF clock, link, AD9364 running, USB) */
    int      rf_initialised;         /* perir_rf_init done on this handle */
    int      rx_running, tx_running;
    uint64_t rx_dropped;             /* RX_DROPPED (64 bit) */
    uint64_t tx_underrun;            /* TX_UNDERRUN (64 bit) */
    uint32_t rx_blocks, tx_blocks, tx_bad_blocks, tx_seq_gaps;
    uint32_t irq_status;             /* IRQ_STATUS */
    uint32_t usb_err_hcrc, usb_err_pcrc, usb_err_resync, usb_err_timeout;  /* FPGA side */
    uint64_t host_frames_bad;        /* USB: frames the library dropped (CRC/format) */
    uint64_t host_rsp_stale;         /* USB: late responses discarded (SEQ mismatch) */
    uint32_t dma_errors;             /* PCIe: rings that ended in ERROR */
} perir_dev_status;

PERIR_API perir_status perir_get_status(perir_device *dev, perir_dev_status *out);

/* diagnostics: raw register access in the PeriR window (owner rules apply in the FPGA) */
PERIR_API perir_status perir_reg_read(perir_device *dev, uint32_t addr, uint32_t *value);
PERIR_API perir_status perir_reg_write(perir_device *dev, uint32_t addr, uint32_t value);

/* ---------------------------------------------------------------- streaming */
typedef struct {
    uint32_t flags;           /* PERIR_STREAM_DISCONT | _FIRST | _LAST | _PARTIAL */
    uint64_t sample_index;    /* index of the first returned sample (data_formats 1.3) */
    uint64_t dropped_total;   /* samples lost since stream start (sample-index gaps) */
} perir_stream_meta;

typedef struct {
    int      running;
    uint64_t blocks;          /* blocks transferred by this stream */
    uint64_t samples;         /* samples transferred by this stream */
    uint64_t dropped;         /* RX: samples lost (gaps); TX: zero samples inserted (underrun) */
    uint32_t bad_blocks;      /* TX: TX_BAD_BLOCK */
    uint32_t seq_gaps;        /* TX: TX_SEQ_GAPS */
    perir_status last_error;
} perir_stream_state;

PERIR_API perir_status perir_stream_open(perir_device *dev, perir_dir dir, perir_format fmt,
                                         double sample_rate, perir_stream **out);
PERIR_API perir_status perir_stream_start(perir_stream *s);
PERIR_API perir_status perir_stream_stop(perir_stream *s);
PERIR_API perir_status perir_stream_close(perir_stream *s);
PERIR_API perir_status perir_stream_read(perir_stream *s, void *buf, size_t nsamples, size_t *got,
                                         int64_t timeout_us, perir_stream_meta *meta);
PERIR_API perir_status perir_stream_write(perir_stream *s, const void *buf, size_t nsamples,
                                          size_t *put, int64_t timeout_us, uint32_t flags);
PERIR_API perir_status perir_stream_status(perir_stream *s, perir_stream_state *out);
PERIR_API perir_status perir_stream_acquire_read(perir_stream *s, const void **buf, size_t *nsamples,
                                                 int64_t timeout_us, perir_stream_meta *meta);
PERIR_API perir_status perir_stream_release_read(perir_stream *s);

#ifdef __cplusplus
}
#endif

#endif /* PERIR_H */
