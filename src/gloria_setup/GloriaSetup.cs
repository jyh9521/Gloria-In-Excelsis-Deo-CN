// GloriaSetup: one-click installer for 그녀의 기사단 Gloria in Excelsis Deo (Korean v4.0.0)
// - CD2 (Setup_CD2.exe, InstallFactory archive): hergloria.exe, SMSound.dll, linker2.exe, data\*
// - CD1 (Setup_Gloria.exe): voice / sound effect WAVs, opening AVI
// - CD3: 23 Red Book audio tracks -> music\trackNN.wav (played by version.dll)
// then copies the Chinese patch that sits next to this exe (data\, version.dll, ddraw.dll).
// Sources can be disc images (.mds/.mdf, .iso, .cue+.bin) or mounted / physical drives.
// Written for C# 5 so the csc.exe that ships with .NET Framework 4.x can build it (no Visual Studio).
using System;
using System.Collections.Generic;
using System.Drawing;
using System.IO;
using System.IO.Compression;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Threading;
using System.Windows.Forms;
using Microsoft.Win32.SafeHandles;

namespace GloriaSetup
{
    static class Program
    {
        [STAThread]
        static void Main()
        {
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            Application.Run(new SetupForm());
        }
    }

    class AudioTrack
    {
        public int Number;
        public string File;      // image file holding the track (null for a drive)
        public long ByteOffset;  // offset of the first sector in File
        public int SectorSize;   // bytes per sector in File (2352 or 2448)
        public long Lba;         // drive: first LBA
        public long Sectors;
    }

    // ------------------------------------------------------------------------
    // Disc sources
    // ------------------------------------------------------------------------
    abstract class DiscSource : IDisposable
    {
        public abstract string SetupExeName { get; }        // root SETUP*.EXE (null if none)
        public abstract Stream OpenSetupExe();
        public abstract List<AudioTrack> GetAudioTracks();
        public abstract int ReadAudio(AudioTrack t, long sectorIndex, int count, byte[] buf); // returns sectors read, 2352 bytes each
        public virtual void Dispose() { }

        public static DiscSource Open(string path)
        {
            path = path.Trim().Trim('"');
            if (path.Length >= 2 && path.Length <= 3 && path[1] == ':')
                return new DriveSource(path.Substring(0, 1).ToUpperInvariant());
            if (!System.IO.File.Exists(path)) throw new Exception("找不到文件：" + path);
            return new ImageSource(path);
        }
    }

    class ImageSource : DiscSource
    {
        string dataFile;          // file holding the ISO9660 data track
        long dataOffset;          // byte offset of the data track's first sector
        int ss, hdr;              // sector size / user data offset
        List<AudioTrack> tracks = new List<AudioTrack>();
        string setupName; long setupLba, setupSize;
        FileStream audioFs; string audioFsName;

        public ImageSource(string path)
        {
            string ext = Path.GetExtension(path).ToLowerInvariant();
            if (ext == ".mds" || ext == ".mdf")
            {
                string mds = Path.ChangeExtension(path, ".mds");
                string mdf = Path.ChangeExtension(path, ".mdf");
                if (!System.IO.File.Exists(mdf)) throw new Exception("找不到与 .mds 同名的 .mdf：" + mdf);
                dataFile = mdf;
                if (System.IO.File.Exists(mds)) ParseMds(mds, mdf);
            }
            else if (ext == ".cue")
            {
                ParseCue(path);
            }
            else
            {
                dataFile = path; // .iso / .bin / .img
            }
            if (dataFile != null) DetectIso();
        }

        void ParseMds(string mdsPath, string mdf)
        {
            byte[] mds = System.IO.File.ReadAllBytes(mdsPath);
            uint sessOff = BitConverter.ToUInt32(mds, 0x50);
            int numBlocks = mds[sessOff + 0x0E];
            uint tbOff = BitConverter.ToUInt32(mds, (int)sessOff + 0x14);
            for (int i = 0; i < numBlocks; i++)
            {
                int o = (int)tbOff + i * 0x50;
                int mode = mds[o];
                int point = mds[o + 4];
                if (point < 1 || point > 99) continue;
                uint extraOff = BitConverter.ToUInt32(mds, o + 0x0C);
                int secSize = BitConverter.ToUInt16(mds, o + 0x10);
                long start = BitConverter.ToInt64(mds, o + 0x28);
                uint len = BitConverter.ToUInt32(mds, (int)extraOff + 4);
                if (mode == 0xA9)
                {
                    AudioTrack t = new AudioTrack();
                    t.Number = point; t.File = mdf; t.ByteOffset = start; t.SectorSize = secSize; t.Sectors = len;
                    tracks.Add(t);
                }
                else if (point == 1)
                {
                    dataOffset = start;
                }
            }
        }

        void ParseCue(string cuePath)
        {
            string dir = Path.GetDirectoryName(cuePath);
            string curFile = null; int curTrack = 0; bool curAudio = false; int curSs = 2352;
            var raw = new List<object[]>(); // file, track, audio, ss, lba
            foreach (string line0 in System.IO.File.ReadAllLines(cuePath, Encoding.Default))
            {
                string line = line0.Trim();
                string up = line.ToUpperInvariant();
                if (up.StartsWith("FILE "))
                {
                    int a = line.IndexOf('"'), b = line.LastIndexOf('"');
                    string name = (a >= 0 && b > a) ? line.Substring(a + 1, b - a - 1) : line.Split(' ')[1];
                    curFile = Path.Combine(dir, name);
                }
                else if (up.StartsWith("TRACK "))
                {
                    string[] p = up.Split(new[] { ' ' }, StringSplitOptions.RemoveEmptyEntries);
                    curTrack = int.Parse(p[1]);
                    curAudio = p[2] == "AUDIO";
                    curSs = p[2].Contains("/2048") ? 2048 : 2352;
                }
                else if (up.StartsWith("INDEX 01"))
                {
                    string[] msf = up.Substring(8).Trim().Split(':');
                    long lba = (long.Parse(msf[0]) * 60 + long.Parse(msf[1])) * 75 + long.Parse(msf[2]);
                    raw.Add(new object[] { curFile, curTrack, curAudio, curSs, lba });
                }
            }
            for (int i = 0; i < raw.Count; i++)
            {
                string f = (string)raw[i][0]; int ssz = (int)raw[i][3]; long lba = (long)raw[i][4];
                long end;
                if (i + 1 < raw.Count && (string)raw[i + 1][0] == f) end = (long)raw[i + 1][4];
                else end = new FileInfo(f).Length / ssz;
                if ((bool)raw[i][2])
                {
                    AudioTrack t = new AudioTrack();
                    t.Number = (int)raw[i][1]; t.File = f; t.ByteOffset = lba * ssz; t.SectorSize = ssz; t.Sectors = end - lba;
                    tracks.Add(t);
                }
                else if (dataFile == null)
                {
                    dataFile = f; dataOffset = lba * ssz;
                }
            }
        }

        void DetectIso()
        {
            using (FileStream fs = System.IO.File.OpenRead(dataFile))
            {
                int[][] cands = { new[] { 2448, 16 }, new[] { 2352, 16 }, new[] { 2048, 0 } };
                byte[] b = new byte[6];
                foreach (int[] c in cands)
                {
                    long pos = dataOffset + 16L * c[0] + c[1];
                    if (pos + 6 > fs.Length) continue;
                    fs.Position = pos;
                    fs.Read(b, 0, 6);
                    if (Encoding.ASCII.GetString(b, 1, 5) == "CD001") { ss = c[0]; hdr = c[1]; break; }
                }
                if (ss == 0) return; // pure audio image
                byte[] pvd = ReadSectors(fs, 16, 2048);
                long rootLba = BitConverter.ToUInt32(pvd, 156 + 2);
                int rootSize = (int)BitConverter.ToUInt32(pvd, 156 + 10);
                byte[] dir = ReadSectors(fs, rootLba, rootSize);
                int i = 0;
                while (i < dir.Length)
                {
                    int len = dir[i];
                    if (len == 0) { i = (i / 2048 + 1) * 2048; continue; }
                    int nl = dir[i + 32];
                    string name = Encoding.ASCII.GetString(dir, i + 33, nl);
                    int semi = name.IndexOf(';'); if (semi >= 0) name = name.Substring(0, semi);
                    long size = BitConverter.ToUInt32(dir, i + 10);
                    if (name.ToUpperInvariant().StartsWith("SETUP") && name.ToUpperInvariant().EndsWith(".EXE") && size > setupSize)
                    {
                        setupName = name; setupLba = BitConverter.ToUInt32(dir, i + 2); setupSize = size;
                    }
                    i += len;
                }
            }
        }

        byte[] ReadSectors(FileStream fs, long lba, int bytes)
        {
            byte[] o = new byte[bytes];
            int done = 0;
            while (done < bytes)
            {
                fs.Position = dataOffset + lba * ss + hdr;
                int take = Math.Min(2048, bytes - done);
                fs.Read(o, done, take);
                done += take; lba++;
            }
            return o;
        }

        public override string SetupExeName { get { return setupName; } }
        public override Stream OpenSetupExe()
        {
            if (setupName == null) throw new Exception("镜像里没有找到 SETUP*.EXE");
            return new SectorStream(dataFile, dataOffset, ss, hdr, setupLba, setupSize);
        }
        public override List<AudioTrack> GetAudioTracks() { return tracks; }
        public override int ReadAudio(AudioTrack t, long sectorIndex, int count, byte[] buf)
        {
            if (audioFs == null || audioFsName != t.File)
            {
                if (audioFs != null) audioFs.Dispose();
                audioFs = new FileStream(t.File, FileMode.Open, FileAccess.Read, FileShare.Read, 1 << 20);
                audioFsName = t.File;
            }
            count = (int)Math.Min(count, t.Sectors - sectorIndex);
            if (count <= 0) return 0;
            audioFs.Position = t.ByteOffset + sectorIndex * t.SectorSize;
            if (t.SectorSize == 2352)
            {
                ReadFull(audioFs, buf, 0, count * 2352);
            }
            else
            {
                byte[] tmp = new byte[count * t.SectorSize];
                ReadFull(audioFs, tmp, 0, tmp.Length);
                for (int s = 0; s < count; s++) Buffer.BlockCopy(tmp, s * t.SectorSize, buf, s * 2352, 2352);
            }
            return count;
        }
        public override void Dispose() { if (audioFs != null) audioFs.Dispose(); }

        internal static void ReadFull(Stream s, byte[] b, int off, int n)
        {
            while (n > 0)
            {
                int r = s.Read(b, off, n);
                if (r <= 0) throw new EndOfStreamException("镜像文件不完整");
                off += r; n -= r;
            }
        }
    }

    // Reads a file stored in an ISO9660 data track of a raw/cooked image as a plain stream
    class SectorStream : Stream
    {
        FileStream fs; long baseOff; int ss, hdr; long lba0, length, pos;
        public SectorStream(string file, long baseOffset, int sectorSize, int header, long lba, long len)
        {
            fs = new FileStream(file, FileMode.Open, FileAccess.Read, FileShare.Read, 1 << 20);
            baseOff = baseOffset; ss = sectorSize; hdr = header; lba0 = lba; length = len;
        }
        public override int Read(byte[] buffer, int offset, int count)
        {
            int total = 0;
            while (count > 0 && pos < length)
            {
                long lba = lba0 + pos / 2048; int inner = (int)(pos % 2048);
                int take = (int)Math.Min(Math.Min(count, 2048 - inner), length - pos);
                fs.Position = baseOff + lba * ss + hdr + inner;
                int r = fs.Read(buffer, offset, take);
                if (r <= 0) break;
                pos += r; offset += r; count -= r; total += r;
            }
            return total;
        }
        public override bool CanRead { get { return true; } }
        public override bool CanSeek { get { return true; } }
        public override bool CanWrite { get { return false; } }
        public override long Length { get { return length; } }
        public override long Position { get { return pos; } set { pos = value; } }
        public override long Seek(long offset, SeekOrigin origin)
        {
            if (origin == SeekOrigin.Begin) pos = offset; else if (origin == SeekOrigin.Current) pos += offset; else pos = length + offset;
            return pos;
        }
        public override void Flush() { }
        public override void SetLength(long value) { throw new NotSupportedException(); }
        public override void Write(byte[] buffer, int offset, int count) { throw new NotSupportedException(); }
        protected override void Dispose(bool disposing) { if (disposing) fs.Dispose(); base.Dispose(disposing); }
    }

    // A physical disc or a disc image mounted by Windows / Daemon Tools etc.
    class DriveSource : DiscSource
    {
        string letter;
        SafeFileHandle dev;
        public DriveSource(string driveLetter) { letter = driveLetter; }

        string FindSetup()
        {
            string root = letter + @":\";
            if (!Directory.Exists(root)) return null;
            string best = null; long bestSize = -1;
            foreach (string f in Directory.GetFiles(root, "SETUP*.EXE"))
            {
                long sz = new FileInfo(f).Length;
                if (sz > bestSize) { best = f; bestSize = sz; }
            }
            return best;
        }
        public override string SetupExeName { get { string s = FindSetup(); return s == null ? null : Path.GetFileName(s); } }
        public override Stream OpenSetupExe()
        {
            string s = FindSetup();
            if (s == null) throw new Exception(letter + ": 盘里没有找到 SETUP*.EXE");
            return new FileStream(s, FileMode.Open, FileAccess.Read, FileShare.Read, 1 << 20);
        }

        const uint GENERIC_READ = 0x80000000, FILE_SHARE_READ = 1, FILE_SHARE_WRITE = 2, OPEN_EXISTING = 3;
        const uint IOCTL_CDROM_READ_TOC = 0x00024000, IOCTL_CDROM_RAW_READ = 0x0002403E;
        [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
        static extern SafeFileHandle CreateFile(string name, uint access, uint share, IntPtr sa, uint disp, uint flags, IntPtr tmpl);
        [DllImport("kernel32.dll", SetLastError = true)]
        static extern bool DeviceIoControl(SafeFileHandle h, uint code, byte[] inBuf, int inSize, byte[] outBuf, int outSize, out int returned, IntPtr ov);

        void OpenDevice()
        {
            if (dev != null) return;
            dev = CreateFile(@"\\.\" + letter + ":", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, IntPtr.Zero, OPEN_EXISTING, 0, IntPtr.Zero);
            if (dev.IsInvalid) throw new Exception("无法打开光驱 " + letter + ":（错误 " + Marshal.GetLastWin32Error() + "）");
        }

        public override List<AudioTrack> GetAudioTracks()
        {
            OpenDevice();
            byte[] toc = new byte[804];
            int ret;
            if (!DeviceIoControl(dev, IOCTL_CDROM_READ_TOC, null, 0, toc, toc.Length, out ret, IntPtr.Zero))
                throw new Exception("读取光盘目录失败（错误 " + Marshal.GetLastWin32Error() + "）");
            int first = toc[2], last = toc[3];
            var list = new List<AudioTrack>();
            int n = last - first + 1;
            for (int i = 0; i < n; i++)
            {
                int o = 4 + i * 8, o2 = 4 + (i + 1) * 8;   // entry n is the lead-out
                bool data = (toc[o + 1] & 0x04) != 0;
                long a = MsfToLba(toc, o + 4), b = MsfToLba(toc, o2 + 4);
                if (data) continue;
                AudioTrack t = new AudioTrack();
                t.Number = toc[o + 2]; t.Lba = a; t.Sectors = b - a;
                list.Add(t);
            }
            return list;
        }
        static long MsfToLba(byte[] b, int o) { return ((long)b[o + 1] * 60 + b[o + 2]) * 75 + b[o + 3] - 150; }

        public override int ReadAudio(AudioTrack t, long sectorIndex, int count, byte[] buf)
        {
            OpenDevice();
            count = (int)Math.Min(Math.Min(count, 20), t.Sectors - sectorIndex);
            if (count <= 0) return 0;
            byte[] info = new byte[16];
            BitConverter.GetBytes((t.Lba + sectorIndex) * 2048).CopyTo(info, 0);
            BitConverter.GetBytes(count).CopyTo(info, 8);
            BitConverter.GetBytes(2).CopyTo(info, 12); // CDDA
            int ret = 0;
            for (int attempt = 0; attempt < 3; attempt++)
            {
                if (DeviceIoControl(dev, IOCTL_CDROM_RAW_READ, info, 16, buf, count * 2352, out ret, IntPtr.Zero)) return count;
            }
            throw new Exception("读取音轨失败（错误 " + Marshal.GetLastWin32Error() + "）");
        }
        public override void Dispose() { if (dev != null) dev.Dispose(); }
    }

    // ------------------------------------------------------------------------
    // Installer logic
    // ------------------------------------------------------------------------
    class Installer
    {
        public const string ExpectedExeSha256 = "13fb74e21ac31ce7cd16f56ba3843eb448778b723672f4f1baf0b4bfaf7f43c8";
        public Action<string> Log;
        public Action<string, double> Progress;   // stage text, 0..1
        public Func<string, bool> Confirm;
        static readonly Encoding Cp949 = Encoding.GetEncoding(949);

        public void Run(string cd1, string cd2, string cd3, string target, string patchDir, bool shortcut)
        {
            using (DiscSource s2 = DiscSource.Open(cd2))
            using (DiscSource s1 = DiscSource.Open(cd1))
            using (DiscSource s3 = string.IsNullOrEmpty(cd3) ? null : DiscSource.Open(cd3))
            {
                CheckSetup(s1, "SETUP_G", "CD1");
                CheckSetup(s2, "SETUP_C", "CD2");
                List<AudioTrack> tracks = null;
                if (s3 != null)
                {
                    tracks = s3.GetAudioTracks();
                    if (tracks.Count < 20) throw new Exception("CD3 里只找到 " + tracks.Count + " 条音轨，请确认选择的是 CD3。");
                }

                long need = 1300L << 20;
                if (tracks != null) foreach (AudioTrack t in tracks) need += t.Sectors * 2352;
                string root = Path.GetPathRoot(Path.GetFullPath(target));
                DriveInfo di = new DriveInfo(root);
                if (di.AvailableFreeSpace < need)
                    throw new Exception(string.Format("{0} 剩余空间不足：需要约 {1:N1} GB。", root, need / 1073741824.0));

                PrepareTarget(target);

                Log("从 CD2 安装游戏主程序与资源…");
                using (Stream st = s2.OpenSetupExe()) ExtractInstallFactory(st, target, "CD2");
                Log("从 CD1 安装语音与音效…");
                using (Stream st = s1.OpenSetupExe()) ExtractInstallFactory(st, target, "CD1");

                string exe = Path.Combine(target, "hergloria.exe");
                string sha = Sha256(exe);
                if (sha != ExpectedExeSha256 &&
                    !Confirm("光盘里的 hergloria.exe 不是本补丁支持的韩文 v4.0.0 版本，汉化与免 CD 补丁将不会生效。\n仍然继续吗？"))
                    throw new OperationCanceledException();

                if (tracks != null)
                {
                    Log("从 CD3 提取背景音乐…");
                    ExtractMusic(s3, tracks, Path.Combine(target, "music"));
                }
                else
                {
                    Log("未选择 CD3：游戏将没有背景音乐。");
                }

                Log("安装中文补丁…");
                ApplyPatch(patchDir, target);
                Directory.CreateDirectory(Path.Combine(target, "savedata"));
                if (shortcut) CreateShortcut(target);
                Progress("完成", 1);
                Log("安装完成：" + target);
            }
        }

        void CheckSetup(DiscSource s, string prefix, string label)
        {
            string n = s.SetupExeName;
            if (n == null) throw new Exception(label + " 里没有找到安装包 SETUP*.EXE，请确认选择的光盘/镜像。");
            if (!n.ToUpperInvariant().StartsWith(prefix))
                throw new Exception(label + " 选择的似乎不是 " + label + "（找到的是 " + n + "），请检查三张盘是否选反。");
        }

        void PrepareTarget(string target)
        {
            Directory.CreateDirectory(target);
            if (File.Exists(Path.Combine(target, "hergloria.exe")) || Directory.Exists(Path.Combine(target, "data")))
            {
                if (!Confirm("目标文件夹里已有游戏文件。\n将删除旧的程序、data、music 和补丁文件后重新安装（savedata 存档会保留）。\n继续吗？"))
                    throw new OperationCanceledException();
                foreach (string d in new[] { "data", "music", "backup_orig_sm", "backup_orig_data" })
                {
                    string p = Path.Combine(target, d);
                    if (Directory.Exists(p)) { ClearReadOnly(p); Directory.Delete(p, true); }
                }
                foreach (string f in Directory.GetFiles(target))
                {
                    File.SetAttributes(f, FileAttributes.Normal);
                    File.Delete(f);
                }
            }
        }

        static void ClearReadOnly(string dir)
        {
            foreach (string f in Directory.GetFiles(dir, "*", SearchOption.AllDirectories)) File.SetAttributes(f, FileAttributes.Normal);
        }

        // InstallFactory: "IFFH" u32 usize, u32 csize, 16 bytes, u8 nameLen, name (CP949), raw deflate data
        void ExtractInstallFactory(Stream st, string target, string label)
        {
            byte[] head = new byte[Math.Min(st.Length, 16L << 20)];
            ImageSource.ReadFull(st, head, 0, head.Length);
            long p = -1;
            for (int i = 0; i + 4 <= head.Length; i++)
                if (head[i] == 'I' && head[i + 1] == 'F' && head[i + 2] == 'F' && head[i + 3] == 'H') { p = i; break; }
            if (p < 0) throw new Exception(label + " 的安装包格式无法识别。");

            byte[] h = new byte[29];
            byte[] copyBuf = new byte[1 << 16];
            int count = 0;
            while (p + 29 <= st.Length)
            {
                st.Position = p;
                ImageSource.ReadFull(st, h, 0, 29);
                if (h[0] != 'I' || h[1] != 'F' || h[2] != 'F' || h[3] != 'H') break;
                long usz = BitConverter.ToUInt32(h, 4), csz = BitConverter.ToUInt32(h, 8);
                int nl = h[28];
                byte[] nb = new byte[nl];
                ImageSource.ReadFull(st, nb, 0, nl);
                string name = Cp949.GetString(nb);
                long dataStart = p + 29 + nl;
                if (name.StartsWith(@"Src\", StringComparison.OrdinalIgnoreCase))
                {
                    string rel = name.Substring(4);
                    bool isDir = rel.EndsWith(@"\");
                    rel = rel.Replace('\\', Path.DirectorySeparatorChar);
                    string dest = Path.Combine(target, rel);
                    if (isDir) Directory.CreateDirectory(dest);
                    else
                    {
                        Directory.CreateDirectory(Path.GetDirectoryName(dest));
                        using (FileStream outFs = new FileStream(dest, FileMode.Create, FileAccess.Write, FileShare.None, 1 << 16))
                        {
                            Stream src = new SubStream(st, dataStart, csz);
                            if (csz != usz) src = new DeflateStream(src, CompressionMode.Decompress);
                            int r;
                            while ((r = src.Read(copyBuf, 0, copyBuf.Length)) > 0) outFs.Write(copyBuf, 0, r);
                            if (outFs.Length != usz) throw new Exception(label + " 解压出错：" + rel);
                        }
                        count++;
                        if ((count & 15) == 0) Progress(label + "：" + rel, (double)dataStart / st.Length);
                    }
                }
                p = dataStart + csz;
            }
            Log(string.Format("  {0}：已安装 {1} 个文件", label, count));
        }

        void ExtractMusic(DiscSource s, List<AudioTrack> tracks, string dir)
        {
            Directory.CreateDirectory(dir);
            byte[] buf = new byte[20 * 2352];
            foreach (AudioTrack t in tracks)
            {
                string path = Path.Combine(dir, string.Format("track{0:D2}.wav", t.Number));
                uint pcm = (uint)(t.Sectors * 2352);
                using (FileStream fs = new FileStream(path, FileMode.Create, FileAccess.Write, FileShare.None, 1 << 20))
                using (BinaryWriter bw = new BinaryWriter(fs))
                {
                    bw.Write(Encoding.ASCII.GetBytes("RIFF")); bw.Write(pcm + 36);
                    bw.Write(Encoding.ASCII.GetBytes("WAVEfmt ")); bw.Write(16u);
                    bw.Write((ushort)1); bw.Write((ushort)2); bw.Write(44100u); bw.Write(176400u);
                    bw.Write((ushort)4); bw.Write((ushort)16);
                    bw.Write(Encoding.ASCII.GetBytes("data")); bw.Write(pcm);
                    long done = 0;
                    while (done < t.Sectors)
                    {
                        int n = s.ReadAudio(t, done, 20, buf);
                        if (n <= 0) break;
                        bw.Write(buf, 0, n * 2352);
                        done += n;
                        if ((done % 1000) < n) Progress(string.Format("CD3：track{0:D2}", t.Number), (double)done / t.Sectors);
                    }
                }
                Log(string.Format("  track{0:D2}.wav（{1:N0} 秒）", t.Number, t.Sectors / 75.0));
            }
        }

        void ApplyPatch(string patchDir, string target)
        {
            string pData = Path.Combine(patchDir, "data");
            if (!Directory.Exists(pData) || !File.Exists(Path.Combine(patchDir, "version.dll")))
                throw new Exception("安装器旁边找不到补丁文件（data 文件夹和 version.dll）。请把整个补丁包解压后再运行。");
            var newFiles = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            string listPath = Path.Combine(patchDir, "patch_new_files.txt");
            if (File.Exists(listPath))
                foreach (string l in File.ReadAllLines(listPath)) if (l.Trim().Length > 0) newFiles.Add(l.Trim());

            string tData = Path.Combine(target, "data");
            string bSm = Path.Combine(target, "backup_orig_sm"), bData = Path.Combine(target, "backup_orig_data");
            Directory.CreateDirectory(bSm); Directory.CreateDirectory(bData);
            string[] files = Directory.GetFiles(pData);
            int i = 0;
            foreach (string f in files)
            {
                string name = Path.GetFileName(f);
                string dest = Path.Combine(tData, name);
                // keep the originals so uninstall_patch.bat can restore them
                if (File.Exists(dest) && !newFiles.Contains(name))
                {
                    string bak = Path.Combine(name.EndsWith(".sm", StringComparison.OrdinalIgnoreCase) ? bSm : bData, name);
                    if (!File.Exists(bak)) File.Copy(dest, bak);
                }
                File.Copy(f, dest, true);
                if ((++i & 31) == 0) Progress("中文补丁", (double)i / files.Length);
            }
            File.Copy(Path.Combine(patchDir, "version.dll"), Path.Combine(target, "version.dll"), true);
            File.Copy(Path.Combine(patchDir, "ddraw.dll"), Path.Combine(target, "ddraw.dll"), true);
            string ini = Path.Combine(target, "ddraw.ini");
            if (File.Exists(ini)) File.Delete(ini);
            Log(string.Format("  已安装 {0} 个补丁文件", files.Length));
        }

        void CreateShortcut(string target)
        {
            try
            {
                string lnk = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory), "她的骑士团.lnk");
                Type t = Type.GetTypeFromProgID("WScript.Shell");
                object sh = Activator.CreateInstance(t);
                object sc = t.InvokeMember("CreateShortcut", BindingFlags.InvokeMethod, null, sh, new object[] { lnk });
                Type st = sc.GetType();
                st.InvokeMember("TargetPath", BindingFlags.SetProperty, null, sc, new object[] { Path.Combine(target, "hergloria.exe") });
                st.InvokeMember("WorkingDirectory", BindingFlags.SetProperty, null, sc, new object[] { target });
                st.InvokeMember("Save", BindingFlags.InvokeMethod, null, sc, null);
                Log("已创建桌面快捷方式。");
            }
            catch (Exception ex) { Log("创建快捷方式失败：" + ex.Message); }
        }

        static string Sha256(string path)
        {
            using (SHA256 h = SHA256.Create())
            using (FileStream fs = File.OpenRead(path))
                return BitConverter.ToString(h.ComputeHash(fs)).Replace("-", "").ToLowerInvariant();
        }
    }

    // Bounded read-only view so DeflateStream's read-ahead never runs into the next entry
    class SubStream : Stream
    {
        Stream b; long start, len, pos;
        public SubStream(Stream baseStream, long offset, long length) { b = baseStream; start = offset; len = length; }
        public override int Read(byte[] buffer, int offset, int count)
        {
            if (pos >= len) return 0;
            count = (int)Math.Min(count, len - pos);
            b.Position = start + pos;
            int r = b.Read(buffer, offset, count);
            pos += r;
            return r;
        }
        public override bool CanRead { get { return true; } }
        public override bool CanSeek { get { return false; } }
        public override bool CanWrite { get { return false; } }
        public override long Length { get { return len; } }
        public override long Position { get { return pos; } set { throw new NotSupportedException(); } }
        public override long Seek(long o, SeekOrigin so) { throw new NotSupportedException(); }
        public override void Flush() { }
        public override void SetLength(long v) { throw new NotSupportedException(); }
        public override void Write(byte[] buf, int o, int c) { throw new NotSupportedException(); }
    }

    // ------------------------------------------------------------------------
    // UI
    // ------------------------------------------------------------------------
    class SetupForm : Form
    {
        TextBox[] cdBox = new TextBox[3];
        TextBox targetBox, logBox;
        CheckBox shortcutBox;
        ProgressBar bar;
        Label stage;
        Button installBtn;
        readonly string patchDir = AppDomain.CurrentDomain.BaseDirectory;

        public SetupForm()
        {
            Text = "她的骑士团 Gloria in Excelsis Deo 简体中文版 安装程序";
            Font = new Font("Microsoft YaHei UI", 9F);
            FormBorderStyle = FormBorderStyle.FixedDialog;
            MaximizeBox = false;
            StartPosition = FormStartPosition.CenterScreen;
            AutoScaleDimensions = new SizeF(96F, 96F);
            AutoScaleMode = AutoScaleMode.Dpi;
            ClientSize = new Size(640, 470);

            var intro = new Label();
            intro.Text = "请选择三张原版光盘（镜像文件 .mds/.mdf/.iso/.cue，或已插入/挂载的光驱盘符如 E:）。\n" +
                         "安装程序会从光盘安装游戏、提取 CD3 背景音乐，并自动打上汉化与免 CD 补丁。";
            intro.SetBounds(16, 12, 610, 40);
            Controls.Add(intro);

            string[] labels = { "CD1（语音）", "CD2（游戏本体）", "CD3（音乐，可选）" };
            for (int i = 0; i < 3; i++)
            {
                int y = 62 + i * 34;
                var l = new Label(); l.Text = labels[i]; l.SetBounds(16, y + 4, 120, 22); Controls.Add(l);
                var tb = new TextBox(); tb.SetBounds(140, y, 390, 24); Controls.Add(tb); cdBox[i] = tb;
                var bt = new Button(); bt.Text = "浏览…"; bt.SetBounds(540, y - 1, 84, 26); Controls.Add(bt);
                int idx = i;
                bt.Click += delegate { BrowseImage(idx); };
            }

            var tl = new Label(); tl.Text = "安装位置"; tl.SetBounds(16, 170, 120, 22); Controls.Add(tl);
            targetBox = new TextBox(); targetBox.SetBounds(140, 166, 390, 24);
            targetBox.Text = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFilesX86), "hergloria");
            Controls.Add(targetBox);
            var tb2 = new Button(); tb2.Text = "浏览…"; tb2.SetBounds(540, 165, 84, 26); Controls.Add(tb2);
            tb2.Click += delegate
            {
                using (var d = new FolderBrowserDialog())
                {
                    d.SelectedPath = targetBox.Text;
                    if (d.ShowDialog(this) == DialogResult.OK) targetBox.Text = d.SelectedPath;
                }
            };

            shortcutBox = new CheckBox(); shortcutBox.Text = "创建桌面快捷方式"; shortcutBox.Checked = true;
            shortcutBox.SetBounds(140, 198, 200, 24); Controls.Add(shortcutBox);

            stage = new Label(); stage.SetBounds(16, 230, 610, 20); Controls.Add(stage);
            bar = new ProgressBar(); bar.SetBounds(16, 252, 608, 20); bar.Maximum = 1000; Controls.Add(bar);
            logBox = new TextBox(); logBox.Multiline = true; logBox.ReadOnly = true; logBox.ScrollBars = ScrollBars.Vertical;
            logBox.SetBounds(16, 280, 608, 136); Controls.Add(logBox);

            installBtn = new Button(); installBtn.Text = "开始安装"; installBtn.SetBounds(424, 428, 100, 30); Controls.Add(installBtn);
            installBtn.Click += delegate { StartInstall(); };
            var close = new Button(); close.Text = "关闭"; close.SetBounds(530, 428, 94, 30); Controls.Add(close);
            close.Click += delegate { Close(); };

            AutoDetect();
        }

        void BrowseImage(int idx)
        {
            using (var d = new OpenFileDialog())
            {
                d.Filter = "光盘镜像 (*.mds;*.mdf;*.iso;*.cue;*.bin;*.img)|*.mds;*.mdf;*.iso;*.cue;*.bin;*.img|所有文件 (*.*)|*.*";
                d.Title = "选择 CD" + (idx + 1) + " 镜像";
                if (d.ShowDialog(this) == DialogResult.OK) cdBox[idx].Text = d.FileName;
            }
        }

        // Prefill from optical drives and from images next to the installer / in "Original Game Files"
        void AutoDetect()
        {
            try
            {
                foreach (DriveInfo d in DriveInfo.GetDrives())
                {
                    if (d.DriveType != DriveType.CDRom || !d.IsReady) continue;
                    string root = d.RootDirectory.FullName;
                    if (Directory.GetFiles(root, "SETUP_G*.EXE").Length > 0) SetIfEmpty(0, root.Substring(0, 2));
                    else if (Directory.GetFiles(root, "SETUP_C*.EXE").Length > 0) SetIfEmpty(1, root.Substring(0, 2));
                    else if (Directory.GetFiles(root, "*.cda").Length >= 20) SetIfEmpty(2, root.Substring(0, 2));
                }
            }
            catch { }
            var dirs = new List<string> { patchDir, Path.Combine(patchDir, ".."), Path.Combine(patchDir, "..", "Original Game Files"), Path.Combine(patchDir, "..", "..", "Original Game Files") };
            foreach (string dir in dirs)
            {
                try
                {
                    if (!Directory.Exists(dir)) continue;
                    foreach (string ext in new[] { "*.mds", "*.cue", "*.iso", "*.mdf" })
                        foreach (string f in Directory.GetFiles(dir, ext))
                        {
                            string n = Path.GetFileNameWithoutExtension(f).ToUpperInvariant().Replace(" ", "");
                            for (int i = 0; i < 3; i++)
                                if (n.EndsWith("CD" + (i + 1)) || n.Contains("CD" + (i + 1) + "_") || n.Contains("DISC" + (i + 1)))
                                    SetIfEmpty(i, Path.GetFullPath(f));
                        }
                }
                catch { }
            }
        }

        void SetIfEmpty(int i, string v) { if (cdBox[i].Text.Length == 0) cdBox[i].Text = v; }

        void Log(string s)
        {
            if (InvokeRequired) { BeginInvoke(new Action<string>(Log), s); return; }
            logBox.AppendText(s + "\r\n");
        }

        void SetProgress(string text, double v)
        {
            if (InvokeRequired) { BeginInvoke(new Action<string, double>(SetProgress), text, v); return; }
            stage.Text = text;
            bar.Value = Math.Max(0, Math.Min(1000, (int)(v * 1000)));
        }

        bool AskYesNo(string msg)
        {
            if (InvokeRequired) return (bool)Invoke(new Func<string, bool>(AskYesNo), msg);
            return MessageBox.Show(this, msg, Text, MessageBoxButtons.YesNo, MessageBoxIcon.Warning) == DialogResult.Yes;
        }

        void StartInstall()
        {
            if (cdBox[0].Text.Trim().Length == 0 || cdBox[1].Text.Trim().Length == 0)
            {
                MessageBox.Show(this, "请至少选择 CD1 和 CD2。", Text, MessageBoxButtons.OK, MessageBoxIcon.Information);
                return;
            }
            if (cdBox[2].Text.Trim().Length == 0 &&
                MessageBox.Show(this, "没有选择 CD3，游戏将没有背景音乐。继续吗？", Text, MessageBoxButtons.YesNo) != DialogResult.Yes)
                return;
            foreach (Control c in Controls) if (c is Button || c is TextBox || c is CheckBox) c.Enabled = c == logBox;
            logBox.Enabled = true;
            string cd1 = cdBox[0].Text, cd2 = cdBox[1].Text, cd3 = cdBox[2].Text.Trim(), target = targetBox.Text.Trim();
            bool sc = shortcutBox.Checked;
            var th = new Thread(delegate ()
            {
                bool ok = false;
                try
                {
                    var inst = new Installer();
                    inst.Log = Log; inst.Progress = SetProgress; inst.Confirm = AskYesNo;
                    inst.Run(cd1, cd2, cd3, target, patchDir, sc);
                    ok = true;
                }
                catch (OperationCanceledException) { Log("已取消。"); }
                catch (UnauthorizedAccessException ex) { Log("[错误] 没有写入权限：" + ex.Message); }
                catch (Exception ex) { Log("[错误] " + ex.Message); }
                BeginInvoke(new Action(delegate
                {
                    foreach (Control c in Controls) c.Enabled = true;
                    if (ok)
                    {
                        installBtn.Enabled = false;
                        MessageBox.Show(this, "安装完成！\n可以从桌面快捷方式或 " + Path.Combine(target, "hergloria.exe") + " 启动游戏。", Text,
                            MessageBoxButtons.OK, MessageBoxIcon.Information);
                    }
                }));
            });
            th.IsBackground = true;
            th.Start();
        }
    }
}
