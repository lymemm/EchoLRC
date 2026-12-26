package com.lymemm.echolrc;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.security.MessageDigest;

/**
 * v0.6.5.1：内置模型文件安装的事务 + 崩溃恢复状态机（纯 Java，无 Android 依赖，便于 JVM 故障注入测试）。
 *
 * 文件状态：{@code <dest>} 正式文件、{@code <dest>.part} 下载/复制临时文件、{@code <dest>.bak} 替换前旧文件。
 * install() 顺序：写 .part → fsync（失败即失败，不忽略）→ 校验 .part → dest→.bak → .part→dest → 校验 dest → 删 .bak。
 * 任意阶段进程崩溃后，下次启动先调用 recoverBackup()：dest 有效则保留并清理 stale .bak；dest 缺失/损坏且 .bak 有效则回滚。
 * 失败时绝不先删除唯一有效旧模型；回滚失败必须在 error 中明确报告（不能假成功）。
 */
public final class ModelFileTransaction {
    private ModelFileTransaction() {}

    /** 仅测试用故障注入：在指定阶段抛出 IOException 模拟 I/O 失败，抛 Error 模拟进程崩溃（不回滚）。生产传 NONE。 */
    public interface Faults {
        void checkpoint(String stage) throws IOException;
    }

    public static final Faults NONE = stage -> {};

    public static final class Outcome {
        public boolean ok = false;
        public boolean recovered = false;
        public String error = "";

        @Override public String toString() {
            return "Outcome{ok=" + ok + ", recovered=" + recovered + ", error='" + error + "'}";
        }
    }

    public static String sha256Hex(File file) {
        try (InputStream in = new FileInputStream(file)) {
            MessageDigest md = MessageDigest.getInstance("SHA-256");
            byte[] buf = new byte[4 * 1024 * 1024];
            int n;
            while ((n = in.read(buf)) > 0) md.update(buf, 0, n);
            StringBuilder sb = new StringBuilder();
            for (byte b : md.digest()) sb.append(String.format("%02x", b & 0xff));
            return sb.toString();
        } catch (Exception e) {
            return "";
        }
    }

    public static boolean matches(File file, long size, String sha256) {
        if (file == null || !file.isFile() || file.length() != size) return false;
        if (sha256 == null || sha256.isEmpty()) return false;
        return sha256.equalsIgnoreCase(sha256Hex(file));
    }

    private static void checkpoint(Faults faults, String stage) throws IOException {
        if (faults != null) faults.checkpoint(stage);
    }

    private static Outcome failure(String message) {
        Outcome o = new Outcome();
        o.error = message == null ? "" : message;
        return o;
    }

    /**
     * 启动时/安装前恢复：只在 dest 缺失或校验失败、且 .bak 校验通过时把 .bak 原子重命名回 dest。
     * dest 已有效：清理 stale .bak（包括 swap 后崩溃的情况）并成功返回（recovered=false）。
     * .bak 不存在或也无效：ok=true（无可恢复备份，由调用方决定重装/报错）；不会删除 .bak 或 dest。
     */
    public static Outcome recoverBackup(File dest, File backup, long size, String sha256, Faults faults) {
        final Outcome o = new Outcome();
        try {
            checkpoint(faults, "recover:start");
            final boolean destOk = matches(dest, size, sha256);
            if (destOk) {
                if (backup != null && backup.exists()) backup.delete();  // swap 成功但删备份前崩溃
                o.ok = true;
                return o;
            }
            if (backup == null || !backup.isFile()) { o.ok = true; return o; }
            if (!matches(backup, size, sha256)) { o.ok = true; return o; }  // 备份也坏：交给调用方重装，但保留备份
            checkpoint(faults, "recover:after-validate-backup");
            if (dest != null && dest.exists() && !dest.delete()) {
                o.error = "recover failed: cannot remove damaged target " + dest.getAbsolutePath();
                return o;
            }
            checkpoint(faults, "recover:after-delete-target");
            if (!backup.renameTo(dest)) {
                o.error = "recover failed: cannot rename .bak back to target; backup retained";
                return o;
            }
            checkpoint(faults, "recover:after-rename");
            if (!matches(dest, size, sha256)) {
                o.error = "recover failed: restored file did not pass size/SHA-256 verification";
                return o;
            }
            o.ok = true;
            o.recovered = true;
            return o;
        } catch (IOException e) {
            o.error = "recover failed during " + e.getMessage() + "; backup retained for next attempt";
            return o;
        }
    }

    /**
     * 写入新内容并事务式替换 dest。
     * 返回失败时必须保留/恢复旧 dest（若旧 dest 存在）；若回滚也失败，error 明确说明且备份保留。
     * Faults 抛出 Error（模拟进程崩溃）时不捕获，调用方可在新“进程”中用 recoverBackup 恢复。
     */
    public static Outcome install(InputStream input, File dest, long size, String sha256, Faults faults) {
        final Outcome o = new Outcome();
        final File tmp = new File(dest.getAbsolutePath() + ".part");
        final File backup = new File(dest.getAbsolutePath() + ".bak");
        final boolean hadDest = dest.exists();
        try {
            if (input == null) return failure("install failed: input stream is null");
            try (InputStream in = input; FileOutputStream out = new FileOutputStream(tmp)) {
                byte[] buf = new byte[4 * 1024 * 1024];
                int n;
                while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
                out.flush();
                // v0.6.5.1：fsync 不得忽略；失败直接放弃 .part，旧 dest 保持不变。
                out.getFD().sync();
            } catch (IOException e) {
                if (tmp.exists()) tmp.delete();
                return failure("install failed while writing .part: " + e.getMessage() + "; old target untouched");
            }
            checkpoint(faults, "after-write");
            checkpoint(faults, "after-fsync-check");  // 仅用于故障注入断言 fsync 已完成
            if (!matches(tmp, size, sha256)) {
                tmp.delete();
                return failure("install failed: .part size/SHA-256 verification mismatch; old target untouched");
            }
            if (backup.exists()) backup.delete();  // stale (recoverBackup 已处理过有效备份)
            if (hadDest && !dest.renameTo(backup)) {
                tmp.delete();
                return failure("install failed: cannot backup old target; old target untouched");
            }
            checkpoint(faults, "after-backup");
            checkpoint(faults, "before-swap");
            if (!tmp.renameTo(dest)) {
                tmp.delete();
                boolean restored = !hadDest || (backup.renameTo(dest) && matches(dest, size, sha256));
                if (!restored) {
                    o.error = "install failed: cannot move .part to target; rollback FAILED; backup retained at " + backup.getAbsolutePath();
                } else {
                    o.error = "install failed: cannot move .part to target; old target " + (hadDest ? "restored" : "was absent");
                }
                return o;
            }
            checkpoint(faults, "after-swap");
            if (!matches(dest, size, sha256)) {
                dest.delete();
                boolean restored = !hadDest || (backup.renameTo(dest) && matches(dest, size, sha256));
                if (!restored) {
                    o.error = "install failed: post-swap verification failed; rollback FAILED; backup retained at " + backup.getAbsolutePath();
                } else {
                    o.error = "install failed: post-swap verification failed; old target " + (hadDest ? "restored" : "was absent");
                }
                return o;
            }
            if (hadDest && backup.exists()) backup.delete();
            o.ok = true;
            return o;
        } catch (IOException e) {
            // IOException 故障注入（after-backup / before-swap 等）：恢复旧 dest，清理 .part。
            if (tmp.exists()) tmp.delete();
            boolean restored = false;
            if (!dest.exists()) {
                if (backup.exists()) restored = backup.renameTo(dest);
                else restored = !hadDest;  // 原本无旧文件：没有可回滚对象，不算回滚失败
            } else {
                restored = true;  // dest 仍在（写/校验阶段失败，或旧文件未被替换）
            }
            o.error = "install failed during " + e.getMessage() + (restored ? "; backup restored / old state retained" : "; rollback FAILED; backup retained at " + backup.getAbsolutePath());
            return o;
        }
    }
}
