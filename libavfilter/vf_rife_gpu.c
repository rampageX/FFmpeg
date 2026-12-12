/*
 * FGS RIFE hardware-frame interpolation bridge.
 * The model runs in a supervised external worker. Only shared GPU texture
 * handles and frame-control metadata cross the process boundary.
 *
 * This file is part of FFmpeg.
 * FFmpeg is free software; you can redistribute it and/or modify it under
 * the terms of the GNU Lesser General Public License as published by the
 * Free Software Foundation; either version 2.1 of the License, or (at your
 * option) any later version.
 */
#include "config.h"
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0602
#endif
#include <windows.h>
#include <stdint.h>
#include "libavutil/avassert.h"
#include "libavutil/frame.h"
#include "libavutil/hwcontext.h"
#include "libavutil/hwcontext_cuda_internal.h"
#include "libavutil/mathematics.h"
#include "libavutil/opt.h"
#include "libavutil/pixdesc.h"
#include "libavutil/rational.h"
#include "filters.h"
#include "video.h"
#include "rife_gpu_bridge.h"

typedef struct RifeContext {
    const AVClass *class;
    AVRational rate;
    AVBufferRef *frames, *cuda_frames, *cuda_device;
    AVFrame *props[2];
    int64_t prop_ids[2], inputs, outputs, origin, last_pts;
    FgsRifeGpuConfig config;
    HMODULE dll;
    void *bridge;
    FgsRifeGpuOpen open;
    FgsRifeGpuNext next;
    FgsRifeGpuPush push;
    FgsRifeGpuPull pull;
    FgsRifeGpuEof eof;
    FgsRifeGpuClose close;
    FgsRifeGpuError error;
    int need, sent_eof, done;
} RifeContext;

#define OFFSET(x) offsetof(RifeContext, x)
#define FLAGS (AV_OPT_FLAG_FILTERING_PARAM|AV_OPT_FLAG_VIDEO_PARAM)
static const AVOption rife_gpu_options[] = {
    { "fps", "Target frame rate", OFFSET(rate), AV_OPT_TYPE_VIDEO_RATE, {.str="60"}, 1, 240, FLAGS },
    { NULL }
};
AVFILTER_DEFINE_CLASS(rife_gpu);

static int bridge_error(AVFilterContext *ctx, const char *operation)
{
    RifeContext *s = ctx->priv;
    av_log(ctx, AV_LOG_ERROR, "RIFE GPU bridge %s: %s (no software fallback)\n",
           operation, s->error ? s->error() : "unknown native error");
    return AVERROR_EXTERNAL;
}

static int load_bridge(AVFilterContext *ctx)
{
    RifeContext *s = ctx->priv;
    wchar_t path[32768], absolute[32768];
    DWORD n = GetEnvironmentVariableW(L"FGS_RIFE_GPU_BRIDGE", path, FF_ARRAY_ELEMS(path));
    DWORD full;
    if (!n || n >= FF_ARRAY_ELEMS(path)) {
        av_log(ctx, AV_LOG_ERROR, "Set FGS_RIFE_GPU_BRIDGE to the absolute pinned FGS bridge DLL path.\n");
        return AVERROR(EINVAL);
    }
    full = GetFullPathNameW(path, FF_ARRAY_ELEMS(absolute), absolute, NULL);
    if (!full || full >= FF_ARRAY_ELEMS(absolute) ||
        CompareStringOrdinal(path, -1, absolute, -1, TRUE) != CSTR_EQUAL) {
        av_log(ctx, AV_LOG_ERROR, "RIFE GPU bridge path must be absolute and normalized.\n");
        return AVERROR(EINVAL);
    }
    s->dll = LoadLibraryExW(path, NULL, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!s->dll) {
        av_log(ctx, AV_LOG_ERROR, "Failed loading RIFE GPU bridge, Win32 error %lu\n", (unsigned long)GetLastError());
        return AVERROR_EXTERNAL;
    }
#define LOAD(member, type) do { \
        s->member = (type)(void*)GetProcAddress(s->dll, "fgs_rife_ipc_" #member); \
        if (!s->member) return bridge_error(ctx, "ABI export " #member); \
    } while (0)
    LOAD(error, FgsRifeGpuError);
    LOAD(open, FgsRifeGpuOpen);
    LOAD(next, FgsRifeGpuNext);
    LOAD(push, FgsRifeGpuPush);
    LOAD(pull, FgsRifeGpuPull);
    LOAD(eof, FgsRifeGpuEof);
    LOAD(close, FgsRifeGpuClose);
#undef LOAD
    return 0;
}

static int config_output(AVFilterLink *outlink)
{
    AVFilterContext *ctx = outlink->src;
    AVFilterLink *inlink = ctx->inputs[0];
    FilterLink *il = ff_filter_link(inlink), *ol = ff_filter_link(outlink);
    RifeContext *s = ctx->priv;
    AVHWFramesContext *frames, *cuda;
    int ret;

    if (!il->hw_frames_ctx || outlink->format != inlink->format || inlink->w < 2 || inlink->h < 2 ||
        ((inlink->w | inlink->h) & 1) || s->rate.num <= 0 || s->rate.den <= 0 ||
        inlink->time_base.num <= 0 || inlink->time_base.den <= 0 ||
        av_cmp_q(s->rate, (AVRational){240,1}) > 0)
        return AVERROR(EINVAL);
    frames = (AVHWFramesContext*)il->hw_frames_ctx->data;
    if (frames->sw_format != AV_PIX_FMT_NV12 && frames->sw_format != AV_PIX_FMT_P010LE) {
        av_log(ctx, AV_LOG_ERROR, "RIFE GPU requires NV12/P010 hardware frames, not %s; insert the existing GPU format filter.\n",
               av_get_pix_fmt_name(frames->sw_format));
        return AVERROR(EINVAL);
    }
    if (inlink->format == AV_PIX_FMT_CUDA) {
        s->cuda_frames = av_buffer_ref(il->hw_frames_ctx);
        s->cuda_device = av_buffer_ref(frames->device_ref);
        if (!s->cuda_frames || !s->cuda_device)
            return AVERROR(ENOMEM);
    } else if (inlink->format == AV_PIX_FMT_VULKAN) {
        ret = av_hwdevice_ctx_create_derived(&s->cuda_device, AV_HWDEVICE_TYPE_CUDA, frames->device_ref, 0);
        if (ret < 0) {
            av_log(ctx, AV_LOG_ERROR, "RIFE requires CUDA derived from the input Vulkan adapter.\n");
            return ret;
        }
        s->cuda_frames = av_hwframe_ctx_alloc(s->cuda_device);
        if (!s->cuda_frames)
            return AVERROR(ENOMEM);
        cuda = (AVHWFramesContext*)s->cuda_frames->data;
        cuda->format = AV_PIX_FMT_CUDA;
        cuda->sw_format = frames->sw_format;
        cuda->width = frames->width;
        cuda->height = frames->height;
        if ((ret = av_hwframe_ctx_init(s->cuda_frames)) < 0)
            return ret;
    } else {
        return AVERROR(EINVAL);
    }

    s->frames = av_buffer_ref(il->hw_frames_ctx);
    ol->hw_frames_ctx = av_buffer_ref(il->hw_frames_ctx);
    if (!s->frames || !ol->hw_frames_ctx)
        return AVERROR(ENOMEM);
    outlink->w = inlink->w;
    outlink->h = inlink->h;
    outlink->sample_aspect_ratio = inlink->sample_aspect_ratio;
    outlink->time_base = av_inv_q(s->rate);
    ol->frame_rate = s->rate;
    s->config.version = FGS_RIFE_GPU_ABI;
    s->config.size = sizeof(s->config);
    s->config.width = inlink->w;
    s->config.height = inlink->h;
    s->config.depth = frames->sw_format == AV_PIX_FMT_P010LE ? 10 : 8;
    s->config.tb_num = inlink->time_base.num;
    s->config.tb_den = inlink->time_base.den;
    s->config.src_num = il->frame_rate.den > 0 ? il->frame_rate.num : 0;
    s->config.src_den = il->frame_rate.den > 0 ? il->frame_rate.den : 0;
    s->config.dst_num = s->rate.num;
    s->config.dst_den = s->rate.den;
    s->need = 1;
    s->last_pts = AV_NOPTS_VALUE;
    s->prop_ids[0] = s->prop_ids[1] = -1;
    return load_bridge(ctx);
}

static uint32_t matrix(const AVFrame *f)
{
    return f->colorspace == AVCOL_SPC_UNSPECIFIED || f->colorspace == AVCOL_SPC_RESERVED
           ? AVCOL_SPC_BT709 : f->colorspace;
}
static uint32_t primaries(const AVFrame *f)
{
    return f->color_primaries <= AVCOL_PRI_RESERVED ? AVCOL_PRI_BT709 : f->color_primaries;
}
static uint32_t transfer(const AVFrame *f)
{
    return f->color_trc == AVCOL_TRC_UNSPECIFIED || f->color_trc == AVCOL_TRC_RESERVED
           || f->color_trc == AVCOL_TRC_RESERVED0 ? AVCOL_TRC_BT709 : f->color_trc;
}
static uint32_t full(const AVFrame *f)
{
    return f->color_range == AVCOL_RANGE_JPEG;
}
static int start_worker(AVFilterContext *ctx, const AVFrame *f)
{
    RifeContext *s = ctx->priv;
    AVHWDeviceContext *dev = (AVHWDeviceContext*)s->cuda_device->data;
    AVCUDADeviceContext *cuda = dev->hwctx;
    FgsRifeGpuMessage m;
    s->config.matrix = matrix(f);
    s->config.primaries = primaries(f);
    s->config.transfer = transfer(f);
    s->config.full = full(f);
    if ((s->config.transfer == AVCOL_TRC_SMPTE2084 || s->config.transfer == AVCOL_TRC_ARIB_STD_B67)
        && s->config.depth != 10) {
        av_log(ctx, AV_LOG_ERROR, "HDR RIFE GPU input must remain 10-bit.\n");
        return AVERROR(EINVAL);
    }
    if (s->open(cuda->cuda_ctx, cuda->stream, &s->config, &s->bridge))
        return bridge_error(ctx, "open");
    if (s->next(s->bridge, &m) || m.type != FGS_RIFE_NEED || m.a != 0)
        return bridge_error(ctx, "initial handshake");
    s->origin = av_rescale_q(f->pts, ctx->inputs[0]->time_base, ctx->outputs[0]->time_base);
    av_log(ctx, AV_LOG_INFO, "RIFE GPU bridge: %dx%d %d-bit %s, hardware frame transport only\n",
           f->width, f->height, s->config.depth,
           f->format == AV_PIX_FMT_VULKAN ? "Vulkan/CUDA/D3D11" : "CUDA/D3D11");
    return 0;
}

static AVFrame *new_hw(AVBufferRef *frames, int w, int h, int *ret)
{
    AVFrame *f = av_frame_alloc();
    if (!f) {
        *ret = AVERROR(ENOMEM);
        return NULL;
    }
    if ((*ret = av_hwframe_get_buffer(frames, f, 0)) < 0) {
        av_frame_free(&f);
        return NULL;
    }
    f->width = w;
    f->height = h;
    return f;
}

static int push_input(AVFilterContext *ctx, AVFrame *f)
{
    RifeContext *s = ctx->priv;
    AVFrame *cuda = NULL, *p = NULL;
    int ret = 0;
    if (f->pts == AV_NOPTS_VALUE || (s->last_pts != AV_NOPTS_VALUE && f->pts <= s->last_pts)
        || f->width != s->config.width || f->height != s->config.height ||
        (f->flags & AV_FRAME_FLAG_INTERLACED)) {
        av_log(ctx, AV_LOG_ERROR, "RIFE GPU requires monotonic progressive fixed-size input.\n");
        return AVERROR(EINVAL);
    }
    if (av_frame_get_side_data(f, AV_FRAME_DATA_DYNAMIC_HDR_PLUS) ||
        av_frame_get_side_data(f, AV_FRAME_DATA_DOVI_RPU_BUFFER) ||
        av_frame_get_side_data(f, AV_FRAME_DATA_DOVI_METADATA) ||
        av_frame_get_side_data(f, AV_FRAME_DATA_DYNAMIC_HDR_VIVID)) {
        av_log(ctx, AV_LOG_ERROR, "RIFE GPU cannot remap dynamic HDR metadata; remove/convert explicitly before interpolation.\n");
        return AVERROR(EINVAL);
    }
    if (!s->bridge && (ret = start_worker(ctx, f)) < 0)
        return ret;
    if (matrix(f) != s->config.matrix || primaries(f) != s->config.primaries ||
        transfer(f) != s->config.transfer || full(f) != s->config.full) {
        av_log(ctx, AV_LOG_ERROR, "Changing RIFE color signal mid-stream is not supported.\n");
        return AVERROR(EINVAL);
    }
    if (f->format == AV_PIX_FMT_VULKAN) {
        cuda = new_hw(s->cuda_frames, f->width, f->height, &ret);
        if (!cuda)
            goto end;
        // FFmpeg's Vulkan/CUDA hwcontext owns the external-memory semaphore
        // ordering. The transfer is device-to-device; no hwdownload.
        if ((ret = av_hwframe_transfer_data(cuda, f, 0)) < 0)
            goto end;
    } else {
        cuda = av_frame_clone(f);
        if (!cuda) { ret = AVERROR(ENOMEM); goto end; }
    }
    if (s->push(s->bridge, cuda->data[0], cuda->linesize[0], cuda->data[1], cuda->linesize[1], f->pts, f->duration)) {
        ret = bridge_error(ctx, "push");
        goto end;
    }
    p = av_frame_alloc();
    if (!p) { ret = AVERROR(ENOMEM); goto end; }
    if ((ret = av_frame_copy_props(p, f)) < 0)
        goto end;
    av_frame_free(&s->props[0]);
    s->props[0] = s->props[1];s->prop_ids[0] = s->prop_ids[1];
    s->props[1] = p;p = NULL;s->prop_ids[1] = s->inputs++;
    s->last_pts = f->pts;s->need = 0;
end:
    av_frame_free(&p);
    av_frame_free(&cuda);
    return ret;
}

static int output_frame(AVFilterContext *ctx, const FgsRifeGpuMessage *m)
{
    RifeContext *s = ctx->priv;
    AVFilterLink *outlink = ctx->outputs[0];
    AVFrame *cuda = NULL, *output = NULL, *props = NULL;
    int ret = 0;
    if (m->a != s->outputs || m->b < 0 ||
        (m->b != s->prop_ids[0] && m->b != s->prop_ids[1]))
        return AVERROR_INVALIDDATA;
    props = m->b == s->prop_ids[1] ? s->props[1] : s->props[0];
    cuda = new_hw(s->cuda_frames, outlink->w, outlink->h, &ret);
    if (!cuda)
        goto end;
    if (s->pull(s->bridge, cuda->data[0], cuda->linesize[0], cuda->data[1], cuda->linesize[1])) {
        ret = bridge_error(ctx, "pull");
        goto end;
    }
    if (outlink->format == AV_PIX_FMT_VULKAN) {
        output = new_hw(s->frames, outlink->w, outlink->h, &ret);
        if (!output)
            goto end;
        if ((ret = av_hwframe_transfer_data(output, cuda, 0)) < 0)
            goto end;
    } else {
        output = cuda;cuda = NULL;
    }
    if ((ret = av_frame_copy_props(output, props)) < 0)
        goto end;
    // These are per-coded-frame properties, not static HDR color metadata.
    av_frame_remove_side_data(output, AV_FRAME_DATA_MOTION_VECTORS);
    av_frame_remove_side_data(output, AV_FRAME_DATA_FILM_GRAIN_PARAMS);
    output->color_range = s->config.full ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;
    output->colorspace = s->config.matrix;
    output->color_primaries = s->config.primaries;
    output->color_trc = s->config.transfer;
    if (s->origin > INT64_MAX - s->outputs) { ret = AVERROR_INVALIDDATA; goto end; }
    output->pts = s->origin + s->outputs++;
    output->duration = 1;
    output->time_base = outlink->time_base;
    ret = ff_filter_frame(outlink, output);
    output = NULL;
    ff_filter_set_ready(ctx, 100);
end:
    av_frame_free(&output);
    av_frame_free(&cuda);
    return ret;
}

static int activate(AVFilterContext *ctx)
{
    RifeContext *s = ctx->priv;
    AVFilterLink *inlink = ctx->inputs[0], *outlink = ctx->outputs[0];
    AVFrame *f = NULL;
    int ret, status;
    int64_t pts;
    FgsRifeGpuMessage m;
    FF_FILTER_FORWARD_STATUS_BACK(outlink, inlink);
    if (s->done)
        return FFERROR_NOT_READY;
    if (!s->need && s->bridge) {
        if (s->next(s->bridge, &m))
            return bridge_error(ctx, "receive");
        if (m.type == FGS_RIFE_OUTPUT)
            return output_frame(ctx, &m);
        if (m.type == FGS_RIFE_DONE) {
            if (!s->sent_eof || m.a != s->outputs || m.b != s->inputs)
                return AVERROR_INVALIDDATA;
            s->done = 1;
            ff_outlink_set_status(outlink, AVERROR_EOF, s->origin + s->outputs);
            return 0;
        }
        if (m.type != FGS_RIFE_NEED || m.a != s->inputs || s->sent_eof)
            return AVERROR_INVALIDDATA;
        s->need = 1;
    }
    ret = ff_inlink_consume_frame(inlink, &f);
    if (ret < 0)
        return ret;
    if (ret > 0) {
        ret = push_input(ctx, f);
        av_frame_free(&f);
        if (ret < 0)
            return ret;
        ff_filter_set_ready(ctx, 100);
        return 0;
    }
    if (ff_inlink_acknowledge_status(inlink, &status, &pts)) {
        if (status != AVERROR_EOF || !s->bridge) {
            s->done = 1;
            ff_outlink_set_status(outlink, status, av_rescale_q(pts, inlink->time_base, outlink->time_base));
            return 0;
        }
        if (s->eof(s->bridge))
            return bridge_error(ctx, "EOS");
        s->sent_eof = 1;s->need = 0;
        ff_filter_set_ready(ctx, 100);
        return 0;
    }
    FF_FILTER_FORWARD_WANTED(outlink, inlink);
    return FFERROR_NOT_READY;
}

static av_cold void uninit(AVFilterContext *ctx)
{
    RifeContext *s = ctx->priv;
    if (s->bridge)
        s->close(s->bridge);
    if (s->dll)
        FreeLibrary(s->dll);
    av_frame_free(&s->props[0]);
    av_frame_free(&s->props[1]);
    av_buffer_unref(&s->cuda_frames);
    av_buffer_unref(&s->cuda_device);
    av_buffer_unref(&s->frames);
}
static const AVFilterPad rife_gpu_inputs[] = {
    { .name = "default", .type = AVMEDIA_TYPE_VIDEO },
};
static const AVFilterPad rife_gpu_outputs[] = {
    { .name = "default", .type = AVMEDIA_TYPE_VIDEO, .config_props = config_output },
};
const FFFilter ff_vf_rife_gpu = {
    .p.name = "rife_gpu",
    .p.description = NULL_IF_CONFIG_SMALL("RIFE frame interpolation using a supervised D3D11/CUDA GPU worker."),
    .p.priv_class = &rife_gpu_class,
    .p.flags = AVFILTER_FLAG_HWDEVICE,
    .priv_size = sizeof(RifeContext),
    .uninit = uninit,
    FILTER_INPUTS(rife_gpu_inputs),
    FILTER_OUTPUTS(rife_gpu_outputs),
#if CONFIG_VULKAN
    FILTER_PIXFMTS(AV_PIX_FMT_CUDA, AV_PIX_FMT_VULKAN),
#else
    FILTER_SINGLE_PIXFMT(AV_PIX_FMT_CUDA),
#endif
    .activate = activate,
    .flags_internal = FF_FILTER_FLAG_HWFRAME_AWARE,
};
