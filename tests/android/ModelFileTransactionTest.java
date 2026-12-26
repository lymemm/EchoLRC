// v0.6.5.1 Android 模型文件事务故障注入测试（纯 JVM，无 Android 依赖）
// 手动运行：
//   javac -d <out> android/app/src/main/java/com/lymemm/echolrc/ModelFileTransaction.java tests/android/ModelFileTransactionTest.java
//   java -cp <out> com.lymemm.echolrc.ModelFileTransactionTest
package com.lymemm.echolrc;

import java.io.*;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;

public final class ModelFileTransactionTest {
    static int failures = 0;
    static int checks = 0;

    static void check(boolean ok, String msg) {
        checks++;
        if (!ok) { failures++; System.err.println("[FAIL] " + msg); }
    }

    static class Crash extends Error { Crash(String m) { super(m); } }

    static class ThrowingStream extends InputStream {
        final byte[] data; int pos = 0; final int limit;
        ThrowingStream(String text, int limit) { data = text.getBytes(StandardCharsets.UTF_8); this.limit = limit; }
        @Override public int read() throws IOException {
            if (pos >= limit) throw new IOException("injected read interruption");
            return pos < data.length ? (data[pos++] & 0xff) : -1;
        }
        @Override public int read(byte[] b, int off, int len) throws IOException {
            if (pos >= limit) throw new IOException("injected read interruption");
            if (pos >= data.length) return -1;
            int n = Math.min(Math.min(len, limit - pos), data.length - pos);
            System.arraycopy(data, pos, b, off, n); pos += n; return n;
        }
    }

    static void write(File f, String s) throws IOException {
        try (FileOutputStream out = new FileOutputStream(f)) { out.write(s.getBytes(StandardCharsets.UTF_8)); }
    }
    static String read(File f) throws IOException { return new String(Files.readAllBytes(f.toPath()), StandardCharsets.UTF_8); }
    static long size(String s) { return s.getBytes(StandardCharsets.UTF_8).length; }
    static String sha(File f) { return ModelFileTransaction.sha256Hex(f); }

    public static void main(String[] args) throws Exception {
        Path td = Files.createTempDirectory("echolrc-modeltrx-");
        File dir = td.toFile();
        try {
            // 1. 正常安装：写 .part → 校验 → 备份旧文件 → 原子替换 → 删备份
            String oldS = "OLD-VALID-MODEL", newS = "NEW-VALID-MODEL-CONTENT";
            File dest = new File(dir, "model.bin");
            write(dest, oldS);
            ModelFileTransaction.Outcome ok = ModelFileTransaction.install(new ByteArrayInputStream(newS.getBytes(StandardCharsets.UTF_8)), dest, size(newS), shaText(newS), ModelFileTransaction.NONE);
            check(ok.ok && read(dest).equals(newS), "normal install should replace with verified new content");
            check(!new File(dest + ".bak").exists() && !new File(dest + ".part").exists(), "normal install should clean backup/part");
            check(!new File(dest + ".verified").exists(), "transaction layer does not create cache");

            // 2. 复制中断：旧模型保持有效，.part 清理
            write(dest, oldS);
            ModelFileTransaction.Outcome interrupted = ModelFileTransaction.install(new ThrowingStream(newS, 3), dest, size(newS), shaText(newS), ModelFileTransaction.NONE);
            check(!interrupted.ok && read(dest).equals(oldS), "interrupted copy must keep old target");
            check(!new File(dest + ".part").exists(), "interrupted copy must remove .part");

            // 3. .part 哈希不匹配：拒绝替换，旧模型不变
            ModelFileTransaction.Outcome badPart = ModelFileTransaction.install(new ByteArrayInputStream("WRONG".getBytes(StandardCharsets.UTF_8)), dest, size(newS), shaText(newS), ModelFileTransaction.NONE);
            check(!badPart.ok && read(dest).equals(oldS), "checksum mismatch must reject and keep old target");

            // 4. 备份后崩溃（模拟进程死亡，Error 不被捕获）：dest 消失，.bak 与 .part 留存；重启 recover 回滚
            write(dest, oldS);
            try {
                ModelFileTransaction.install(new ByteArrayInputStream(newS.getBytes(StandardCharsets.UTF_8)), dest, size(newS), shaText(newS), stage -> {
                    if (stage.equals("after-backup")) throw new Crash("crash after backup");
                });
                check(false, "expected Crash after-backup");
            } catch (Crash expected) { /* simulate process death */ }
            check(!dest.exists() && new File(dest + ".bak").exists() && new File(dest + ".part").exists(), "crash-after-backup should leave dest missing, backup + part");
            ModelFileTransaction.Outcome rec = ModelFileTransaction.recoverBackup(dest, new File(dest + ".bak"), size(oldS), shaText(oldS), ModelFileTransaction.NONE);
            check(rec.ok && rec.recovered && read(dest).equals(oldS), "recoverBackup must restore valid old model after crash");

            // 5. 替换失败（before-swap IOException）→ 回滚被检查且成功
            new File(dest + ".part").delete(); new File(dest + ".bak").delete();
            write(dest, oldS);
            ModelFileTransaction.Outcome swapFail = ModelFileTransaction.install(new ByteArrayInputStream(newS.getBytes(StandardCharsets.UTF_8)), dest, size(newS), shaText(newS), stage -> {
                if (stage.equals("before-swap")) throw new IOException("injected swap failure");
            });
            check(!swapFail.ok, "before-swap IOException must report failure");
            check(read(dest).equals(oldS), "before-swap failure must restore old target");
            check(!new File(dest + ".part").exists() && !new File(dest + ".bak").exists(), "before-swap failure rollback cleans temp/backup");

            // 6. 恢复失败（删 dest 后 rename 前抛 IOException）→ 报告失败且 backup 保留；下次重试可恢复
            write(dest, oldS);
            File backup = new File(dest + ".bak");
            check(dest.renameTo(backup), "prepare backup for recovery-failure test");
            ModelFileTransaction.Outcome recFail = ModelFileTransaction.recoverBackup(dest, backup, size(oldS), shaText(oldS), stage -> {
                if (stage.equals("recover:after-delete-target")) throw new IOException("injected restore failure");
            });
            check(!recFail.ok && !dest.exists() && backup.exists(), "failed recovery must report failure and retain backup");
            ModelFileTransaction.Outcome recRetry = ModelFileTransaction.recoverBackup(dest, backup, size(oldS), shaText(oldS), ModelFileTransaction.NONE);
            check(recRetry.ok && recRetry.recovered && read(dest).equals(oldS), "recovery retry must restore old model");

            // 7. swap 之后崩溃：dest 已是新内容且校验通过；recover 应保留新文件并清 stale .bak
            write(dest, oldS);
            try {
                ModelFileTransaction.install(new ByteArrayInputStream(newS.getBytes(StandardCharsets.UTF_8)), dest, size(newS), shaText(newS), stage -> {
                    if (stage.equals("after-swap")) throw new Crash("crash after swap");
                });
                check(false, "expected Crash after-swap");
            } catch (Crash expected) { }
            check(read(dest).equals(newS) && new File(dest + ".bak").exists(), "crash-after-swap should leave new dest + old backup");
            ModelFileTransaction.Outcome rec2 = ModelFileTransaction.recoverBackup(dest, new File(dest + ".bak"), size(newS), shaText(newS), ModelFileTransaction.NONE);
            check(rec2.ok && !rec2.recovered && read(dest).equals(newS), "recoverBackup must keep valid new target after swap crash");
            check(!new File(dest + ".bak").exists(), "recoverBackup must remove stale backup when target valid");

            // 8. 损坏 dest + 有效 backup：回滚到旧模型
            write(dest, "CORRUPTED-NEW");
            write(new File(dest + ".bak"), oldS);
            ModelFileTransaction.Outcome rec3 = ModelFileTransaction.recoverBackup(dest, new File(dest + ".bak"), size(oldS), shaText(oldS), ModelFileTransaction.NONE);
            check(rec3.ok && rec3.recovered && read(dest).equals(oldS), "damaged dest should roll back to valid backup");
        } finally {
            try (var walk = Files.walk(td)) { walk.sorted(java.util.Comparator.reverseOrder()).forEach(p -> { try { Files.deleteIfExists(p); } catch (IOException ignored) {} }); }
        }
        if (failures == 0) System.out.println("ModelFileTransactionTest: all " + checks + " checks passed");
        else { System.err.println("ModelFileTransactionTest: " + failures + " of " + checks + " checks failed"); System.exit(1); }
    }

    static String shaText(String s) {
        try {
            File tmp = File.createTempFile("echolrc-sha", ".tmp");
            write(tmp, s); String h = ModelFileTransaction.sha256Hex(tmp); tmp.delete(); return h;
        } catch (IOException e) { throw new RuntimeException(e); }
    }
}
