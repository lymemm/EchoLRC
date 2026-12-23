// FFmpeg 媒体信息 JNI 桥：用 libavformat 读取本地音频时长、流信息并解码重采样为 16kHz 单声道 16bit PCM WAV
#include "jni_helpers.h"

#include <cstdio>
#include <cstdint>
#include <string>
#include <limits>

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libavutil/samplefmt.h>
#include <libswresample/swresample.h>
}

namespace {

jstring convertToWav(JNIEnv *env, jstring jinput, jstring joutput, jobject cancellation) {
    const auto input = echolrc::android::fromJava(env, jinput);
    const auto output = echolrc::android::fromJava(env, joutput);
    echolrc::android::Callback cancel(env, cancellation, "isCancelled", "()Z");
    if (cancel.cancelled()) return env->NewStringUTF("已取消");

    AVFormatContext *fmt = nullptr;
    fmt = avformat_alloc_context();
    if (!fmt) return env->NewStringUTF("内存不足");
    fmt->interrupt_callback.opaque = &cancel;
    fmt->interrupt_callback.callback = [](void *p) -> int {
        return static_cast<echolrc::android::Callback *>(p)->cancelled() ? 1 : 0;
    };
    if (avformat_open_input(&fmt, input.c_str(), nullptr, nullptr) < 0) {
        return env->NewStringUTF("无法打开音频文件（格式不受支持或没有访问权限）");
    }
    if (avformat_find_stream_info(fmt, nullptr) < 0) {
        avformat_close_input(&fmt);
        return env->NewStringUTF("无法解析音频流信息");
    }
    const int audioIndex = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (audioIndex < 0) {
        avformat_close_input(&fmt);
        return env->NewStringUTF("文件中没有音频流");
    }
    AVStream *stream = fmt->streams[audioIndex];
    const AVCodec *decoder = avcodec_find_decoder(stream->codecpar->codec_id);
    if (!decoder) {
        avformat_close_input(&fmt);
        return env->NewStringUTF("找不到对应的音频解码器");
    }
    AVCodecContext *codec = avcodec_alloc_context3(decoder);
    if (!codec) {
        avformat_close_input(&fmt);
        return env->NewStringUTF("内存不足");
    }
    avcodec_parameters_to_context(codec, stream->codecpar);
    if (avcodec_open2(codec, decoder, nullptr) < 0) {
        avcodec_free_context(&codec);
        avformat_close_input(&fmt);
        return env->NewStringUTF("无法打开音频解码器");
    }

    SwrContext *swr = nullptr;
    AVChannelLayout outLayout = AV_CHANNEL_LAYOUT_MONO;
    AVChannelLayout fallbackLayout = AV_CHANNEL_LAYOUT_STEREO;
    const AVChannelLayout *inLayout = codec->ch_layout.nb_channels == 0 ? &fallbackLayout : &codec->ch_layout;
    int swrRet = swr_alloc_set_opts2(&swr, &outLayout, AV_SAMPLE_FMT_S16, 16000, inLayout, codec->sample_fmt, codec->sample_rate, 0, nullptr);
    if (swrRet < 0 || swr_init(swr) < 0) {
        if (swr) swr_free(&swr);
        avcodec_free_context(&codec);
        avformat_close_input(&fmt);
        return env->NewStringUTF("无法初始化音频重采样（16kHz 单声道）");
    }

    // 增量写出 PCM；内存只保留一个解码帧，不随音频长度增长。
    FILE *file = std::fopen(output.c_str(), "wb");
    AVPacket *pkt = av_packet_alloc();
    AVFrame *frame = av_frame_alloc();
    uint8_t *outBuf[1] = {nullptr};
    int outCap = 0;
    std::uint32_t dataBytes = 0;
    const char blank[44] = {};
    bool ok = file && pkt && frame && std::fwrite(blank, 1, 44, file) == 44;
    auto writeSamples = [&](const uint8_t **samples, int count) -> bool {
        const int capacity = swr_get_out_samples(swr, count);
        if (capacity < 0) return false;
        if (capacity == 0) return true;
        if (capacity > outCap) {
            av_freep(&outBuf[0]);
            if (av_samples_alloc(outBuf, nullptr, 1, capacity, AV_SAMPLE_FMT_S16, 0) < 0) return false;
            outCap = capacity;
        }
        const int converted = swr_convert(swr, outBuf, outCap, samples, count);
        if (converted < 0) return false;
        const auto bytes = static_cast<std::uint64_t>(converted) * 2;
        if (bytes > std::numeric_limits<std::uint32_t>::max() - 36ULL - dataBytes ||
            std::fwrite(outBuf[0], 1, static_cast<std::size_t>(bytes), file) != bytes) return false;
        dataBytes += static_cast<std::uint32_t>(bytes);
        return true;
    };
    auto drain = [&]() -> bool {
        while (!cancel.cancelled()) {
            const int ret = avcodec_receive_frame(codec, frame);
            if (ret != 0) return ret == AVERROR(EAGAIN) || ret == AVERROR_EOF;
            if (!writeSamples(const_cast<const uint8_t **>(frame->extended_data), frame->nb_samples)) return false;
        }
        return false;
    };

    int readResult = AVERROR_EOF;
    while (ok && !cancel.cancelled() && (readResult = av_read_frame(fmt, pkt)) >= 0) {
        if (pkt->stream_index == audioIndex) ok = avcodec_send_packet(codec, pkt) >= 0 && drain();
        av_packet_unref(pkt);
    }
    if (ok && !cancel.cancelled() && readResult == AVERROR_EOF) {
        ok = avcodec_send_packet(codec, nullptr) >= 0 && drain();
        while (ok && !cancel.cancelled()) {
            const auto before = dataBytes;
            ok = writeSamples(nullptr, 0);
            if (before == dataBytes) break;
        }
    } else {
        ok = false;
    }

    if (ok && !cancel.cancelled() && dataBytes != 0 && std::fseek(file, 0, SEEK_SET) == 0) {
        // Android arm64 is little-endian; RIFF lengths are little-endian uint32.
        const auto u32 = [&](std::uint32_t v) { return std::fwrite(&v, 4, 1, file) == 1; };
        const auto u16 = [&](std::uint16_t v) { return std::fwrite(&v, 2, 1, file) == 1; };
        ok = std::fwrite("RIFF", 1, 4, file) == 4 && u32(36 + dataBytes) &&
             std::fwrite("WAVEfmt ", 1, 8, file) == 8 && u32(16) && u16(1) && u16(1) &&
             u32(16000) && u32(32000) && u16(2) && u16(16) && std::fwrite("data", 1, 4, file) == 4 && u32(dataBytes);
    } else {
        ok = false;
    }
    if (file && std::fclose(file) != 0) ok = false;
    const bool cancelled = cancel.cancelled();
    if (!ok || cancelled) std::remove(output.c_str());
    if (outBuf[0]) av_freep(&outBuf[0]);
    av_frame_free(&frame);
    av_packet_free(&pkt);
    swr_free(&swr);
    avcodec_free_context(&codec);
    avformat_close_input(&fmt);
    return env->NewStringUTF(cancelled ? "已取消" : ok ? "" : "音频解码或写入失败（文件损坏、为空或空间不足）");
}

}  // namespace

extern "C" JNIEXPORT jstring JNICALL Java_com_lymemm_echolrc_MediaBridge_convertToWav(
    JNIEnv *env, jclass, jstring input, jstring output) {
    return convertToWav(env, input, output, nullptr);
}

extern "C" JNIEXPORT jstring JNICALL Java_com_lymemm_echolrc_MediaBridge_convertToWavCancellable(
    JNIEnv *env, jclass, jstring input, jstring output, jobject cancellation) {
    return convertToWav(env, input, output, cancellation);
}
