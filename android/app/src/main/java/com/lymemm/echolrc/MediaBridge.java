package com.lymemm.echolrc;

/** 音视频解码 JNI 桥：通过本地 libffmpeg.so 将 MP3/WAV/FLAC/M4A 转为 16kHz mono 16bit PCM WAV。 */
public final class MediaBridge {
    private MediaBridge() {}

    /**
     * 解码并重采样。
     * @return 空字符串表示成功；否则为中文错误信息。
     */
    public static native String convertToWav(String inputPath, String outputWavPath);
    public static native String convertToWavCancellable(String inputPath, String outputWavPath,
                                                       NativeCore.CancelListener cancellation);
}
