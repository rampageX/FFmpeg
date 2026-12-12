/*
 * FGS source-proven HDR static side-data restoration.
 * This file is part of FFmpeg, licensed under the GNU Lesser General Public
 * License version 2.1 or (at your option) any later version.
 */
#include "libavutil/frame.h"
#include "libavutil/mastering_display_metadata.h"
#include "libavutil/opt.h"
#include "libavutil/rational.h"
#include "filters.h"
#include "video.h"
#include <stdint.h>
#include <limits.h>
#include <stdlib.h>
#include <errno.h>

typedef struct FgsHdrStaticContext {
    const AVClass *class;
    char *values;
    uint32_t v[14];
    AVMasteringDisplayMetadata md;
} FgsHdrStaticContext;

#define OFFSET(x) offsetof(FgsHdrStaticContext, x)
#define FLAGS (AV_OPT_FLAG_FILTERING_PARAM | AV_OPT_FLAG_VIDEO_PARAM)
static const AVOption fgs_hdr_static_options[] = {
    { "values", "MDCV/CLLI flags, GBR/white chromaticities, max/min luminance, MaxCLL/MaxFALL (HEVC integer units; slash-separated)",
      OFFSET(values), AV_OPT_TYPE_STRING, {.str=NULL}, 0, 0, FLAGS },
    { NULL }
};
AVFILTER_DEFINE_CLASS(fgs_hdr_static);

static int exact_rational(AVRational *q, uint32_t n, int d)
{
    if (!av_reduce(&q->num, &q->den, n, d, INT_MAX))
        return AVERROR(EINVAL);
    return 0;
}

static av_cold int init(AVFilterContext *ctx)
{
    FgsHdrStaticContext *s = ctx->priv;
    const char *p = s->values;
    int i;
    if (!p)
        return AVERROR(EINVAL);
    for (i = 0; i < 14; i++) {
        char *end = NULL;
        unsigned long long n;
        if (*p < '0' || *p > '9')
            return AVERROR(EINVAL);
        errno = 0;
        n = strtoull(p, &end, 10);
        if (errno || end == p || n > UINT32_MAX ||
            (i < 13 ? *end != '/' : *end != 0))
            return AVERROR(EINVAL);
        s->v[i] = n;
        p = end + (i < 13);
    }
    if (s->v[0] > 1 || s->v[1] > 1 || s->v[12] > 65535 ||
        s->v[13] > 65535 || (s->v[0] && s->v[10] < s->v[11]))
        return AVERROR(EINVAL);
    if (s->v[0]) {
        // HEVC bitstream uses G,B,R; FFmpeg side data uses R,G,B.
        static const int order[] = { 6, 2, 4 };
        for (i = 0; i < 8; i++)
            if (s->v[2 + i] > 50000)
                return AVERROR(EINVAL);
        for (i = 0; i < 3; i++) {
            if (exact_rational(&s->md.display_primaries[i][0], s->v[order[i]], 50000) < 0 ||
                exact_rational(&s->md.display_primaries[i][1], s->v[order[i]+1], 50000) < 0)
                return AVERROR(EINVAL);
        }
        if (exact_rational(&s->md.white_point[0], s->v[8], 50000) < 0 ||
            exact_rational(&s->md.white_point[1], s->v[9], 50000) < 0 ||
            exact_rational(&s->md.max_luminance, s->v[10], 10000) < 0 ||
            exact_rational(&s->md.min_luminance, s->v[11], 10000) < 0)
            return AVERROR(EINVAL);
        s->md.has_primaries = s->md.has_luminance = 1;
    }
    return 0;
}
// NVENC enables static metadata from the negotiated filter link's global
// side data before opening its encoder session, not from the first picture.
static int config_props(AVFilterLink *outlink)
{
    FgsHdrStaticContext *s = outlink->src->priv;
    AVFrameSideData *sd;
    av_frame_side_data_remove(&outlink->side_data, &outlink->nb_side_data,
                              AV_FRAME_DATA_MASTERING_DISPLAY_METADATA);
    av_frame_side_data_remove(&outlink->side_data, &outlink->nb_side_data,
                              AV_FRAME_DATA_CONTENT_LIGHT_LEVEL);
    if (s->v[0]) {
        sd = av_frame_side_data_new(&outlink->side_data, &outlink->nb_side_data,
                                   AV_FRAME_DATA_MASTERING_DISPLAY_METADATA,
                                   sizeof(s->md), 0);
        if (!sd)
            return AVERROR(ENOMEM);
        *(AVMasteringDisplayMetadata *)sd->data = s->md;
    }
    if (s->v[1]) {
        AVContentLightMetadata *cl;
        sd = av_frame_side_data_new(&outlink->side_data, &outlink->nb_side_data,
                                   AV_FRAME_DATA_CONTENT_LIGHT_LEVEL,
                                   sizeof(*cl), 0);
        if (!sd)
            return AVERROR(ENOMEM);
        cl = (AVContentLightMetadata *)sd->data;
        cl->MaxCLL = s->v[12];
        cl->MaxFALL = s->v[13];
    }
    return 0;
}
static int filter_frame(AVFilterLink *inlink, AVFrame *frame)
{
    AVFilterContext *ctx = inlink->dst;
    FgsHdrStaticContext *s = ctx->priv;
    if (frame->color_trc != AVCOL_TRC_SMPTE2084 &&
        frame->color_trc != AVCOL_TRC_ARIB_STD_B67) {
        av_log(ctx, AV_LOG_ERROR, "Source-proven HDR metadata cannot be attached to SDR frames.\n");
        av_frame_free(&frame);
        return AVERROR(EINVAL);
    }
    av_frame_remove_side_data(frame, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA);
    av_frame_remove_side_data(frame, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL);
    if (s->v[0]) {
        AVMasteringDisplayMetadata *md = av_mastering_display_metadata_create_side_data(frame);
        if (!md) { av_frame_free(&frame); return AVERROR(ENOMEM); }
        *md = s->md;
    }
    if (s->v[1]) {
        AVContentLightMetadata *cl = av_content_light_metadata_create_side_data(frame);
        if (!cl) { av_frame_free(&frame); return AVERROR(ENOMEM); }
        cl->MaxCLL = s->v[12];
        cl->MaxFALL = s->v[13];
    }
    return ff_filter_frame(ctx->outputs[0], frame);
}
static const AVFilterPad inputs[] = {
    { .name = "default", .type = AVMEDIA_TYPE_VIDEO, .filter_frame = filter_frame },
};
static const AVFilterPad outputs[] = {
    { .name = "default", .type = AVMEDIA_TYPE_VIDEO, .config_props = config_props },
};
const FFFilter ff_vf_fgs_hdr_static = {
    .p.name = "fgs_hdr_static",
    .p.description = NULL_IF_CONFIG_SMALL("Restore exact source-proven static HDR side data without touching pixels."),
    .p.priv_class = &fgs_hdr_static_class,
    .p.flags = AVFILTER_FLAG_METADATA_ONLY,
    .priv_size = sizeof(FgsHdrStaticContext),
    .init = init,
    FILTER_INPUTS(inputs),
    FILTER_OUTPUTS(outputs),
};
