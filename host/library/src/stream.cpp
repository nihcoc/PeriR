// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
// libperir streams (docs/host-api.md section 6): one RX and one TX stream per device. The
// backend moves whole blocks (32-byte header + wire samples, docs/data_formats.md 2.2); this
// layer checks headers, tracks the sample index, converts formats and builds TX blocks.
#include <algorithm>
#include <chrono>
#include <cstring>
#include <thread>

#include "convert.h"
#include "device.h"
#include "perir_regs.h"

using namespace perir;

struct perir_stream {
    perir_device *dev = nullptr;
    perir_dir dir = PERIR_DIR_RX;
    perir_format fmt = PERIR_FMT_CS16;     // host format
    perir_format wire = PERIR_FMT_CS16;    // CS16, or CS8 on USB
    uint32_t wbytes = 4;
    double rate = 0.0;
    bool running = false;

    // RX: the block being consumed
    bool have_block = false;
    bool direct_held = false;
    BlockView blk;
    uint32_t blk_nsamp = 0, blk_pos = 0, blk_flags = 0;
    uint64_t blk_idx = 0;
    uint64_t next_idx = 0;
    bool idx_valid = false;
    unsigned skipped = 0;                  // blocks left over from the previous stream (PCIe)

    // TX: the block being filled
    uint8_t *tbuf = nullptr;
    size_t tcap = 0;
    uint32_t tfill = 0, tnom = 0, tseq = 0;
    uint64_t tidx = 0;
    bool tfirst = true;
    uint32_t tx_seen_base = 0;             // TX_BLOCKS + TX_BAD_BLOCK at start

    uint64_t blocks = 0, samples = 0, dropped = 0;
    perir_status last_error = PERIR_OK;
};

namespace {

uint32_t le32(const uint8_t *p)
{
    uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

uint64_t le64(const uint8_t *p)
{
    uint64_t v;
    std::memcpy(&v, p, 8);
    return v;
}

void put32(uint8_t *p, uint32_t v)
{
    std::memcpy(p, &v, 4);
}

void put64(uint8_t *p, uint64_t v)
{
    std::memcpy(p, &v, 8);
}

using clk = std::chrono::steady_clock;

clk::time_point deadline_of(int64_t timeout_us)
{
    return clk::now() + std::chrono::microseconds(timeout_us > 0 ? timeout_us : 0);
}

int64_t remaining_us(clk::time_point dl)
{
    auto d = std::chrono::duration_cast<std::chrono::microseconds>(dl - clk::now()).count();
    return d > 0 ? d : 0;
}

uint32_t dest_code(perir_device *dev)
{
    return dev->be->transport() == PERIR_TRANSPORT_PCIE ? PERIR_OWNER_PCIE : PERIR_OWNER_USB;
}

// validates the header of the block in s->blk and loads its fields
perir_status take_header(perir_stream *s)
{
    const uint8_t *h = s->blk.data;
    if (s->blk.bytes < PERIR_BLOCK_HDR_BYTES || le32(h) != PERIR_BLOCK_MAGIC)
        return PERIR_E_PROTOCOL;
    uint32_t vf = le32(h + 4);
    uint32_t fmt = vf >> 16;
    uint32_t nsamp = le32(h + 12);
    if ((vf & 0xFFu) != PERIR_BLOCK_VERSION || fmt != (s->wire == PERIR_FMT_CS8 ? 1u : 0u) ||
        PERIR_BLOCK_HDR_BYTES + (uint64_t)nsamp * s->wbytes > s->blk.bytes)
        return PERIR_E_PROTOCOL;
    s->blk_flags = (vf >> 8) & 0xFFu;
    s->blk_nsamp = nsamp;
    s->blk_idx = le64(h + 16);
    s->blk_pos = 0;
    // the sample index restarts with every stream (FIRST); a jump otherwise is a loss
    if ((s->blk_flags & PERIR_BLK_FLAG_FIRST) || !s->idx_valid) {
        s->next_idx = s->blk_idx;
        s->idx_valid = true;
    } else if (s->blk_idx > s->next_idx) {
        s->dropped += s->blk_idx - s->next_idx;
        s->blk_flags |= PERIR_BLK_FLAG_DISCONT;
        s->next_idx = s->blk_idx;
    }
    return PERIR_OK;
}

// A PCIe stream begins with a FIRST block. The FPGA finishes a DMA packet that a stop cut off, so
// the end of the previous stream can come before it: a block without FIRST, or without samples.
constexpr unsigned kMaxLeftOver = 8;

bool left_over(perir_stream *s)
{
    if (s->idx_valid || s->dev->be->transport() != PERIR_TRANSPORT_PCIE || s->skipped >= kMaxLeftOver)
        return false;
    uint32_t flags = (le32(s->blk.data + 4) >> 8) & 0xFFu, nsamp = le32(s->blk.data + 12);
    if ((flags & PERIR_BLK_FLAG_FIRST) && (nsamp || (flags & PERIR_BLK_FLAG_LAST)))
        return false;
    s->skipped++;
    return true;
}

// next valid RX block; bad headers are dropped and remembered in last_error
perir_status next_block(perir_stream *s, int64_t timeout_us)
{
    auto dl = deadline_of(timeout_us);
    for (;;) {
        perir_status r = s->dev->be->rx_get(remaining_us(dl), &s->blk);
        if (r)
            return r;
        if (s->blk.bytes >= PERIR_BLOCK_HDR_BYTES && le32(s->blk.data) == PERIR_BLOCK_MAGIC && left_over(s)) {
            s->dev->be->rx_put();
            continue;
        }
        r = take_header(s);
        if (r == PERIR_OK) {
            s->have_block = true;
            s->blocks++;
            return PERIR_OK;
        }
        s->last_error = r;
        s->dev->be->rx_put();
    }
}

void finish_block(perir_stream *s)
{
    s->dev->be->rx_put();
    s->have_block = false;
}

perir_status tx_submit_block(perir_stream *s, bool last)
{
    uint8_t *h = s->tbuf;
    uint32_t flags = 0;
    if (s->tfirst)
        flags |= PERIR_BLK_FLAG_FIRST;
    if (last)
        flags |= PERIR_BLK_FLAG_LAST;
    if (s->tfill < s->tnom)
        flags |= PERIR_BLK_FLAG_PARTIAL;
    put32(h, PERIR_BLOCK_MAGIC);
    put32(h + 4, PERIR_BLOCK_VERSION | flags << 8 | (s->wire == PERIR_FMT_CS8 ? 1u : 0u) << 16);
    put32(h + 8, s->tseq);
    put32(h + 12, s->tfill);
    put64(h + 16, s->tidx);
    put64(h + 24, 0);
    perir_status r = s->dev->be->tx_submit(PERIR_BLOCK_HDR_BYTES + (size_t)s->tfill * s->wbytes);
    s->tbuf = nullptr;
    if (r)
        return r;
    s->tseq++;
    s->tidx += s->tfill;
    s->samples += s->tfill;
    s->blocks++;
    s->tfill = 0;
    s->tfirst = last;     // the block after a LAST starts a new burst
    return PERIR_OK;
}

perir_status tx_buffer(perir_stream *s, int64_t timeout_us)
{
    if (s->tbuf)
        return PERIR_OK;
    perir_status r = s->dev->be->tx_get(timeout_us, &s->tbuf, &s->tcap);
    if (r)
        return r;
    uint32_t fit = (uint32_t)((s->tcap - PERIR_BLOCK_HDR_BYTES) / s->wbytes);
    s->tnom = std::min(s->tnom, fit);
    s->tfill = 0;
    return PERIR_OK;
}

// AD_CTRL.TX_PA_EN switches the TX amplifier supply (IC13, rev B; no pin on rev A). It follows
// the TX stream; the FPGA also forces it off whenever it forces the streams off.
perir_status tx_pa_enable(perir_device *dev, bool on)
{
    uint32_t v = 0;
    perir_status r = dev->be->reg_read(PERIR_REG_AD_CTRL, &v);
    if (r)
        return r;
    v = on ? (v | PERIR_AD_CTRL_TX_PA_EN_MASK) : (v & ~PERIR_AD_CTRL_TX_PA_EN_MASK);
    return dev->be->reg_write(PERIR_REG_AD_CTRL, v);
}

uint32_t tx_blocks_seen(perir_device *dev, uint32_t *out)
{
    const uint32_t a[2] = {PERIR_REG_TX_BLOCKS, PERIR_REG_TX_BAD_BLOCK};
    uint32_t v[2] = {0, 0};
    perir_status r = dev->be->reg_read_multi(a, v, 2);
    *out = v[0] + v[1];
    return r;
}

// Before TX_EN is cleared (which flushes the FPGA's TX FIFO): wait until the FPGA has taken
// every block of this stream (TX_BLOCKS + TX_BAD_BLOCK, 32-bit counters, wrap-safe) and the
// burst has drained (STRM_STATUS.TX_RUNNING = 0), so a stop does not cut off the burst's end.
perir_status tx_drain(perir_stream *s)
{
    auto dl = clk::now() + std::chrono::milliseconds(3000);   // FIFO + ring at the lowest rates
    for (;;) {
        uint32_t seen = 0, st = 0;
        perir_status r = tx_blocks_seen(s->dev, &seen);
        if (!r)
            r = s->dev->be->reg_read(PERIR_REG_STRM_STATUS, &st);
        if (r)
            return r;
        if ((uint32_t)(seen - s->tx_seen_base) >= (uint32_t)s->blocks && !(st & PERIR_STRM_STATUS_TX_RUNNING_MASK))
            return PERIR_OK;
        if (clk::now() > dl)
            return PERIR_E_TIMEOUT;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

uint32_t nominal_tx_samples(perir_stream *s)
{
    if (s->dev->be->transport() == PERIR_TRANSPORT_PCIE)
        return PERIR_PCIE_BLOCK_SAMPLES;
    uint32_t n = PERIR_USB_BLOCK_SAMPLES_DEFAULT;
    s->dev->be->reg_read(PERIR_REG_USB_BLOCK_SAMPLES, &n);
    return n ? n : 1;
}

} // namespace

namespace perir {

bool stream_is_running(const perir_stream *s)
{
    return s->running;
}

double usb_wire_bytes(uint32_t wbytes)
{
    return wbytes + (double)(PERIR_BLOCK_HDR_BYTES + PERIR_USB_FRAME_OVERHEAD) / PERIR_USB_BLOCK_SAMPLES_DEFAULT;
}

double usb_budget_used(perir_device *dev, const perir_stream *except)
{
    double sum = 0.0;
    for (const perir_stream *s : {dev->rx, dev->tx})
        if (s && s != except)
            sum += s->rate * usb_wire_bytes(s->wbytes);
    return sum;
}

} // namespace perir

// ---------------------------------------------------------------- API

extern "C" PERIR_API perir_status perir_stream_open(perir_device *dev, perir_dir dir, perir_format fmt,
                                                   double sample_rate, perir_stream **out)
{
    if (!dev || !out || (dir != PERIR_DIR_RX && dir != PERIR_DIR_TX) ||
        (fmt != PERIR_FMT_CS8 && fmt != PERIR_FMT_CS16 && fmt != PERIR_FMT_CF32))
        return PERIR_E_RANGE;
    std::lock_guard<std::recursive_mutex> l(dev->mu);
    perir_status r = require_owner(dev);
    if (r)
        return r;
    perir_stream *&slot = dir == PERIR_DIR_RX ? dev->rx : dev->tx;
    if (slot)
        return PERIR_E_BUSY;
    if (!dev->rf)
        return PERIR_E_STATE;
    bool usb = dev->be->transport() == PERIR_TRANSPORT_USB;
    if (fmt == PERIR_FMT_CS8 && (!usb || !(dev->caps & PERIR_CAPS_CS8_MASK)))
        return PERIR_E_UNSUPPORTED;
    double rate = host_rate(dev);
    if (sample_rate > 0.0 && std::abs(sample_rate - rate) > 1e-6 * rate)
        return PERIR_E_RANGE;      // set the rate with perir_set_sample_rate first

    auto s = new perir_stream;
    s->dev = dev;
    s->dir = dir;
    s->fmt = fmt;
    s->rate = rate;
    if (usb) {
        // USB_FORMAT is shared by RX and TX: the first stream chooses, the second follows
        perir_stream *other = dir == PERIR_DIR_RX ? dev->tx : dev->rx;
        if (other) {
            s->wire = other->wire;
        } else {
            s->wire = fmt == PERIR_FMT_CS8 ? PERIR_FMT_CS8 : PERIR_FMT_CS16;
            r = dev->be->reg_write(PERIR_REG_USB_FORMAT, s->wire == PERIR_FMT_CS8 ? 1u : 0u);
        }
        s->wbytes = s->wire == PERIR_FMT_CS8 ? 2 : 4;
        // H5: refuse a stream that would exceed the shared FT245 budget
        double need = rate * usb_wire_bytes(s->wbytes);
        if (!r && need + usb_budget_used(dev, nullptr) > kUsbBudgetBytesPerSecond * (1 + 1e-9))
            r = PERIR_E_RANGE;
    }
    if (r) {
        delete s;
        return r;
    }
    s->tnom = nominal_tx_samples(s);
    slot = s;
    *out = s;
    return PERIR_OK;
}

extern "C" PERIR_API perir_status perir_stream_start(perir_stream *s)
{
    if (!s)
        return PERIR_E_STATE;
    perir_device *dev = s->dev;
    std::lock_guard<std::recursive_mutex> l(dev->mu);
    perir_status r = require_owner(dev);
    if (r)
        return r;
    if (s->running)
        return PERIR_OK;
    s->blocks = s->samples = s->dropped = 0;
    s->last_error = PERIR_OK;
    if (s->dir == PERIR_DIR_RX) {
        s->idx_valid = false;
        s->skipped = 0;
        s->have_block = false;
        r = dev->be->rx_prepare();
        if (!r)
            r = strm_update(dev, PERIR_STRM_CTRL_RX_EN_MASK | PERIR_STRM_CTRL_RX_DEST_MASK,
                            PERIR_STRM_CTRL_RX_EN_MASK | dest_code(dev) << PERIR_STRM_CTRL_RX_DEST_LSB);
    } else {
        s->tseq = 0;
        s->tidx = 0;
        s->tfirst = true;
        s->tbuf = nullptr;
        s->tnom = nominal_tx_samples(s);
        // nothing queued earlier may go out; before tx_prepare, so the FPGA has emptied its FIFOs
        // long before the first new block arrives
        r = strm_update(dev, PERIR_STRM_CTRL_TX_EN_MASK, PERIR_STRM_CTRL_TX_FLUSH_MASK);
        if (!r)
            r = tx_blocks_seen(dev, &s->tx_seen_base);
        if (!r)
            r = dev->be->tx_prepare();
        if (!r)
            r = strm_update(dev, PERIR_STRM_CTRL_TX_EN_MASK | PERIR_STRM_CTRL_TX_SRC_MASK,
                            PERIR_STRM_CTRL_TX_EN_MASK | dest_code(dev) << PERIR_STRM_CTRL_TX_SRC_LSB);
        if (!r)
            r = tx_pa_enable(dev, true);
    }
    if (!r) {
        s->running = true;
        return PERIR_OK;
    }
    // undo a partial start; the first error is the one to report
    if (s->dir == PERIR_DIR_RX) {
        strm_update(dev, PERIR_STRM_CTRL_RX_EN_MASK, 0);
        dev->be->rx_finish();
    } else {
        tx_pa_enable(dev, false);
        strm_update(dev, PERIR_STRM_CTRL_TX_EN_MASK, 0);
        dev->be->tx_finish();
    }
    return r;
}

extern "C" PERIR_API perir_status perir_stream_stop(perir_stream *s)
{
    if (!s)
        return PERIR_E_STATE;
    perir_device *dev = s->dev;
    std::lock_guard<std::recursive_mutex> l(dev->mu);
    if (!s->running)
        return PERIR_OK;
    perir_status r;
    if (s->dir == PERIR_DIR_RX) {
        r = strm_update(dev, PERIR_STRM_CTRL_RX_EN_MASK, 0);
        if (s->have_block || s->direct_held)
            dev->be->rx_put();
        s->have_block = s->direct_held = false;
        perir_status r2 = dev->be->rx_finish();
        if (!r)
            r = r2;
    } else {
        // close the burst so the FPGA ends it after the queued samples
        r = PERIR_OK;
        if (s->tbuf || !s->tfirst) {
            r = tx_buffer(s, 100000);
            if (!r)
                r = tx_submit_block(s, true);
        }
        if (!r)
            r = tx_drain(s);
        perir_status r2 = tx_pa_enable(dev, false);   // amplifier off before TX stops
        if (!r)
            r = r2;
        r2 = strm_update(dev, PERIR_STRM_CTRL_TX_EN_MASK, 0);
        if (!r)
            r = r2;
        r2 = dev->be->tx_finish();
        if (!r)
            r = r2;
        s->tbuf = nullptr;
    }
    s->running = false;
    return r;
}

extern "C" PERIR_API perir_status perir_stream_close(perir_stream *s)
{
    if (!s)
        return PERIR_E_STATE;
    perir_device *dev = s->dev;
    std::lock_guard<std::recursive_mutex> l(dev->mu);
    if (s->running)
        perir_stream_stop(s);
    if (dev->rx == s)
        dev->rx = nullptr;
    if (dev->tx == s)
        dev->tx = nullptr;
    delete s;
    return PERIR_OK;
}

extern "C" PERIR_API perir_status perir_stream_read(perir_stream *s, void *buf, size_t nsamples, size_t *got,
                                                   int64_t timeout_us, perir_stream_meta *meta)
{
    if (got)
        *got = 0;
    if (!s || s->dir != PERIR_DIR_RX || (!buf && nsamples))
        return PERIR_E_RANGE;
    if (s->direct_held)
        return PERIR_E_STATE;
    if (!s->running) {
        if (timeout_us > 0)
            std::this_thread::sleep_for(std::chrono::microseconds(timeout_us));
        return PERIR_E_TIMEOUT;
    }
    auto dl = deadline_of(timeout_us);
    size_t n = 0;
    size_t hb = host_sample_bytes(s->fmt);
    bool first = true;
    perir_status r = PERIR_OK;
    while (n < nsamples) {
        if (!s->have_block) {
            r = next_block(s, remaining_us(dl));
            if (r)
                break;
            // a discontinuity starts a new read so its meta reports it
            if (!first && (s->blk_flags & (PERIR_BLK_FLAG_DISCONT | PERIR_BLK_FLAG_FIRST)))
                break;
        }
        if (first && meta) {
            meta->flags = s->blk_flags & (s->blk_pos ? ~(PERIR_BLK_FLAG_DISCONT | PERIR_BLK_FLAG_FIRST) : ~0u);
            meta->sample_index = s->blk_idx + s->blk_pos;
        }
        first = false;
        uint32_t avail = s->blk_nsamp - s->blk_pos;
        size_t take = std::min<size_t>(avail, nsamples - n);
        wire_to_host(s->blk.data + PERIR_BLOCK_HDR_BYTES + (size_t)s->blk_pos * s->wbytes, s->wire,
                     static_cast<uint8_t *>(buf) + n * hb, s->fmt, take);
        n += take;
        s->blk_pos += (uint32_t)take;
        s->next_idx += take;
        bool last = (s->blk_flags & PERIR_BLK_FLAG_LAST) != 0;
        if (s->blk_pos == s->blk_nsamp) {
            finish_block(s);
            if (last) {
                if (meta)
                    meta->flags |= PERIR_STREAM_LAST;
                break;          // stream boundary
            }
        }
    }
    s->samples += n;
    if (got)
        *got = n;
    if (meta)
        meta->dropped_total = s->dropped;
    if (r == PERIR_E_TIMEOUT && n > 0 && n < nsamples)
        return PERIR_E_TIMEOUT;     // *got is valid
    if (r && r != PERIR_E_TIMEOUT) {
        s->last_error = r;
        return r;
    }
    return n > 0 || nsamples == 0 ? PERIR_OK : r;
}

extern "C" PERIR_API perir_status perir_stream_write(perir_stream *s, const void *buf, size_t nsamples,
                                                    size_t *put, int64_t timeout_us, uint32_t flags)
{
    if (put)
        *put = 0;
    if (!s || s->dir != PERIR_DIR_TX || (!buf && nsamples))
        return PERIR_E_RANGE;
    if (!s->running)
        return PERIR_E_STATE;
    auto dl = deadline_of(timeout_us);
    size_t n = 0, hb = host_sample_bytes(s->fmt);
    perir_status r = PERIR_OK;
    while (n < nsamples) {
        r = tx_buffer(s, remaining_us(dl));
        if (r)
            break;
        size_t take = std::min<size_t>(s->tnom - s->tfill, nsamples - n);
        host_to_wire(static_cast<const uint8_t *>(buf) + n * hb, s->fmt,
                     s->tbuf + PERIR_BLOCK_HDR_BYTES + (size_t)s->tfill * s->wbytes, s->wire, take);
        s->tfill += (uint32_t)take;
        n += take;
        bool end = (flags & PERIR_STREAM_END_BURST) && n == nsamples;
        if (s->tfill == s->tnom) {
            r = tx_submit_block(s, end);
            if (r)
                break;
            if (end)
                flags &= ~PERIR_STREAM_END_BURST;   // burst already closed
        }
    }
    if (!r && (flags & PERIR_STREAM_END_BURST)) {
        // the end of the burst in a partial (or empty, header-only) block
        r = tx_buffer(s, remaining_us(dl));
        if (!r)
            r = tx_submit_block(s, true);
    }
    if (put)
        *put = n;
    if (r && r != PERIR_E_TIMEOUT)
        s->last_error = r;
    return r;
}

extern "C" PERIR_API perir_status perir_stream_status(perir_stream *s, perir_stream_state *out)
{
    if (!s || !out)
        return PERIR_E_RANGE;
    perir_device *dev = s->dev;
    std::lock_guard<std::recursive_mutex> l(dev->mu);
    std::memset(out, 0, sizeof(*out));
    out->running = s->running;
    out->blocks = s->blocks;
    out->samples = s->samples;
    out->last_error = s->last_error;
    if (s->dir == PERIR_DIR_RX) {
        out->dropped = s->dropped;
        return PERIR_OK;
    }
    perir_status r = read_u64(dev, PERIR_REG_TX_UNDERRUN_LO, PERIR_REG_TX_UNDERRUN_HI, &out->dropped);
    const uint32_t a[2] = {PERIR_REG_TX_BAD_BLOCK, PERIR_REG_TX_SEQ_GAPS};
    uint32_t v[2] = {0, 0};
    if (!r)
        r = dev->be->reg_read_multi(a, v, 2);
    out->bad_blocks = v[0];
    out->seq_gaps = v[1];
    return r;
}

extern "C" PERIR_API perir_status perir_stream_acquire_read(perir_stream *s, const void **buf, size_t *nsamples,
                                                           int64_t timeout_us, perir_stream_meta *meta)
{
    if (!s || !buf || !nsamples || s->dir != PERIR_DIR_RX)
        return PERIR_E_RANGE;
    if (!s->dev->be->direct_rx_buffers() || s->fmt != PERIR_FMT_CS16)
        return PERIR_E_UNSUPPORTED;
    if (s->direct_held || (s->have_block && s->blk_pos))
        return PERIR_E_STATE;
    if (!s->running)
        return PERIR_E_TIMEOUT;
    if (!s->have_block) {
        perir_status r = next_block(s, timeout_us);
        if (r)
            return r;
    }
    *buf = s->blk.data + PERIR_BLOCK_HDR_BYTES;
    *nsamples = s->blk_nsamp;
    if (meta) {
        meta->flags = s->blk_flags;
        meta->sample_index = s->blk_idx;
        meta->dropped_total = s->dropped;
    }
    s->next_idx += s->blk_nsamp;
    s->samples += s->blk_nsamp;
    s->have_block = false;
    s->direct_held = true;
    return PERIR_OK;
}

extern "C" PERIR_API perir_status perir_stream_release_read(perir_stream *s)
{
    if (!s || !s->direct_held)
        return PERIR_E_STATE;
    s->direct_held = false;
    return s->dev->be->rx_put();
}
