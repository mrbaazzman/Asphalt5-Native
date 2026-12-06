using System;
using System.Collections.Generic;
using System.Drawing;
using System.IO;
using System.IO.Compression;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Runtime.InteropServices.ComTypes;
using System.Text;
using System.Threading;
using System.Windows.Forms;

[assembly: AssemblyTitle("Asphalt 5 Multi-Edition Setup")]
[assembly: AssemblyDescription("Clean PC setup utility for Asphalt 5 Native (3.3.7, 3.4.1, 3.2.4 SE)")]
[assembly: AssemblyCompany("Asphalt 5 Native")]
[assembly: AssemblyProduct("Asphalt 5 Native")]
[assembly: AssemblyCopyright("Asphalt 5 Native Contributors")]
[assembly: AssemblyVersion("3.3.7.0")]
[assembly: AssemblyFileVersion("3.3.7.0")]

namespace Asphalt5Installer
{
    [ComImport]
    [Guid("00021401-0000-0000-C000-000000000046")]
    internal class ShellLink
    {
    }

    [ComImport]
    [InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    [Guid("000214F9-0000-0000-C000-000000000046")]
    internal interface IShellLinkW
    {
        void GetPath([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder pszFile, int cchMaxPath, IntPtr pfd, int fFlags);
        void GetIDList(out IntPtr ppidl);
        void SetIDList(IntPtr pidl);
        void GetDescription([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder pszName, int cchMaxName);
        void SetDescription([MarshalAs(UnmanagedType.LPWStr)] string pszName);
        void GetWorkingDirectory([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder pszDir, int cchMaxPath);
        void SetWorkingDirectory([MarshalAs(UnmanagedType.LPWStr)] string pszDir);
        void GetArguments([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder pszArgs, int cchMaxPath);
        void SetArguments([MarshalAs(UnmanagedType.LPWStr)] string pszArgs);
        void GetHotkey(out short pwHotkey);
        void SetHotkey(short wHotkey);
        void GetShowCmd(out int piShowCmd);
        void SetShowCmd(int iShowCmd);
        void GetIconLocation([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder pszIconPath, int cchIconPath, out int piIcon);
        void SetIconLocation([MarshalAs(UnmanagedType.LPWStr)] string pszIconPath, int iIcon);
        void SetRelativePath([MarshalAs(UnmanagedType.LPWStr)] string pszPathRel, int dwReserved);
        void Resolve(IntPtr hwnd, int fFlags);
        void SetPath([MarshalAs(UnmanagedType.LPWStr)] string pszFile);
    }

    internal sealed class EditionSpec
    {
        public string Id;
        public string DisplayName;
        public string ShortTitle;
        public string ExeTargetName;
        public string[] ExePayloadNames;
        public string GuestBinName;
        public string GameDataDir;
        public string[] NeighborDataNames;
        public string ExtractRelDir;
        public string UserDataDir;
        public string ShortcutName;
        public string DebugShortcutName;
        public string DebugLogName;
        public string DataLabel;
        public string DataHint;
        public bool RequireLocalData;

        public override string ToString()
        {
            return DisplayName;
        }
    }

    internal sealed class InstallJob
    {
        public EditionSpec Edition;
        public string ApkPath;
        public string DataDirPath;
        public string DestDir;
        public bool CreateDesktopShortcut;
    }

    internal sealed class NativeMemoryStream : Stream
    {
        private readonly IntPtr ptr;
        private readonly long length;
        private long pos;

        public NativeMemoryStream(IntPtr ptr, long length)
        {
            this.ptr = ptr;
            this.length = length;
            this.pos = 0;
        }

        public override bool CanRead { get { return true; } }
        public override bool CanSeek { get { return true; } }
        public override bool CanWrite { get { return false; } }
        public override long Length { get { return length; } }
        public override long Position
        {
            get { return pos; }
            set { Seek(value, SeekOrigin.Begin); }
        }

        public override void Flush() { }
        public override void SetLength(long value) { throw new NotSupportedException(); }
        public override void Write(byte[] buffer, int offset, int count) { throw new NotSupportedException(); }

        public override long Seek(long offset, SeekOrigin origin)
        {
            long next;
            if (origin == SeekOrigin.Begin) next = offset;
            else if (origin == SeekOrigin.Current) next = pos + offset;
            else next = length + offset;
            if (next < 0 || next > length)
                throw new ArgumentOutOfRangeException("offset");
            pos = next;
            return pos;
        }

        public override int Read(byte[] buffer, int offset, int count)
        {
            if (pos >= length || count <= 0) return 0;
            long avail = length - pos;
            int n = count < avail ? count : (int)avail;
            Marshal.Copy(new IntPtr(ptr.ToInt64() + pos), buffer, offset, n);
            pos += n;
            return n;
        }
    }

    internal static class InstallerEngine
    {
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
        private static extern IntPtr FindResourceW(IntPtr hModule, IntPtr lpName, IntPtr lpType);

        [DllImport("kernel32.dll")]
        private static extern IntPtr LoadResource(IntPtr hModule, IntPtr hResInfo);

        [DllImport("kernel32.dll")]
        private static extern IntPtr LockResource(IntPtr hResData);

        [DllImport("kernel32.dll")]
        private static extern uint SizeofResource(IntPtr hModule, IntPtr hResInfo);

        private const string PayloadPrefix = "Asphalt5.Payload.";
        private const string PayloadZipResource = "Asphalt5.Payload.zip";
        private static readonly string[] SharedDlls = { "libEGL.dll", "libGLESv2.dll", "d3dcompiler_47.dll" };

        public static readonly EditionSpec[] Editions = new EditionSpec[]
        {
            new EditionSpec
            {
                Id = "3.3.7",
                DisplayName = "Asphalt 5 HD 3.3.7 (Android HD / Online CDN)",
                ShortTitle = "Asphalt 5 HD 3.3.7",
                ExeTargetName = "Asphalt5_337.exe",
                ExePayloadNames = new string[] { "Asphalt5_337.exe", "asphalt5_win.exe" },
                GuestBinName = "guest.bin",
                GameDataDir = "gamedata",
                NeighborDataNames = new string[] { "gamedata" },
                ExtractRelDir = Path.Combine("analysis", "apk_extract"),
                UserDataDir = "userdata",
                ShortcutName = "Asphalt 5 HD 3.3.7.lnk",
                DebugShortcutName = "Asphalt5 (3.3.7) - Debug Logs.lnk",
                DebugLogName = "asphalt5_3.3.7_debug.log",
                DataLabel = "Data Folder (Opt.):",
                DataHint = "Optional for 3.3.7 (leave blank to download in-game from Gameloft servers, or pick gamedata\\).",
                RequireLocalData = false
            },
            new EditionSpec
            {
                Id = "3.4.1",
                DisplayName = "Asphalt 5 3.4.1 (Gameloft CDN)",
                ShortTitle = "Asphalt 5 3.4.1",
                ExeTargetName = "Asphalt5_341.exe",
                ExePayloadNames = new string[] { "Asphalt5_341.exe", "asphalt5_341_win.exe" },
                GuestBinName = "guest_341.bin",
                GameDataDir = "gamedata_341",
                NeighborDataNames = new string[] { "gamedata_341" },
                ExtractRelDir = Path.Combine("analysis", "apk_extract_341"),
                UserDataDir = "userdata_341",
                ShortcutName = "Asphalt 5 3.4.1.lnk",
                DebugShortcutName = "Asphalt5 (3.4.1) - Debug Logs.lnk",
                DebugLogName = "asphalt5_3.4.1_debug.log",
                DataLabel = "Data Folder (Opt.):",
                DataHint = "Optional for 3.4.1 (leave blank to download in-game from Gameloft servers, or pick gamedata_341\\).",
                RequireLocalData = false
            },
            new EditionSpec
            {
                Id = "3.2.4",
                DisplayName = "Asphalt 5 3.2.4 Sony Ericsson (Offline Data)",
                ShortTitle = "Asphalt 5 3.2.4 SE",
                ExeTargetName = "Asphalt5_324.exe",
                ExePayloadNames = new string[] { "Asphalt5_324.exe", "asphalt5_324_win.exe" },
                GuestBinName = "guest_324.bin",
                GameDataDir = "gamedata_324",
                NeighborDataNames = new string[] { "GloftA5HD", "gamedata_324" },
                ExtractRelDir = Path.Combine("analysis", "apk_extract_324"),
                UserDataDir = "userdata_324",
                ShortcutName = "Asphalt 5 3.2.4 SE.lnk",
                DebugShortcutName = "Asphalt5 (3.2.4 SE) - Debug Logs.lnk",
                DebugLogName = "asphalt5_3.2.4_debug.log",
                DataLabel = "Data Folder (Req.):",
                DataHint = "Required for 3.2.4 SE: select your GloftA5HD or gamedata_324 folder (servers are offline).",
                RequireLocalData = true
            }
        };

        public static EditionSpec FindEditionById(string id)
        {
            if (string.IsNullOrEmpty(id)) return null;
            string norm = id.Trim();
            foreach (EditionSpec ed in Editions)
            {
                if (string.Equals(ed.Id, norm, StringComparison.OrdinalIgnoreCase))
                    return ed;
            }
            return null;
        }

        private static Stream OpenRsrcArchiveStream()
        {
            IntPtr hMod = Marshal.GetHINSTANCE(typeof(Program).Module);
            if (hMod == IntPtr.Zero) return null;
            IntPtr hInfo = FindResourceW(hMod, new IntPtr(101), new IntPtr(10));
            if (hInfo == IntPtr.Zero) return null;
            uint sz = SizeofResource(hMod, hInfo);
            if (sz == 0) return null;
            IntPtr hData = LoadResource(hMod, hInfo);
            if (hData == IntPtr.Zero) return null;
            IntPtr p = LockResource(hData);
            if (p == IntPtr.Zero) return null;
            return new NativeMemoryStream(p, sz);
        }

        public static bool HasEmbeddedArchive(Assembly asm)
        {
            return asm.GetManifestResourceInfo(PayloadZipResource) != null;
        }

        public static bool HasEmbeddedPayload(Assembly asm, EditionSpec ed)
        {
            if (asm.GetManifestResourceInfo(PayloadPrefix + ed.ExePayloadNames[0]) == null)
                return false;
            if (asm.GetManifestResourceInfo(PayloadPrefix + ed.GuestBinName) == null)
                return false;
            foreach (string dll in SharedDlls)
            {
                if (asm.GetManifestResourceInfo(PayloadPrefix + dll) == null)
                    return false;
            }
            return true;
        }

        public static string NormalizeInstallPath(string raw)
        {
            if (string.IsNullOrEmpty(raw))
                return string.Empty;

            string s = raw.Trim().Replace('/', '\\');
            while (s.Contains("\\\\"))
                s = s.Replace("\\\\", "\\");
            s = s.TrimEnd('\\');
            if (s.Length == 0)
                return string.Empty;

            string tail = Path.GetFileName(s);
            if (string.Equals(tail, "Asphalt5", StringComparison.OrdinalIgnoreCase))
                return s;

            return s + "\\Asphalt5";
        }

        public static string FindPayloadDir(EditionSpec ed, out string exeFileName)
        {
            exeFileName = null;
            string exeDir = AppDomain.CurrentDomain.BaseDirectory.TrimEnd('\\');
            string parentDir = Path.GetDirectoryName(exeDir);
            List<string> cands = new List<string>();
            cands.Add(Path.Combine(exeDir, "payload"));
            cands.Add(exeDir);
            if (!string.IsNullOrEmpty(parentDir))
            {
                cands.Add(Path.Combine(parentDir, "build", "release"));
                cands.Add(Path.Combine(parentDir, "build"));
                cands.Add(Path.Combine(parentDir, "release"));
                string grandDir = Path.GetDirectoryName(parentDir);
                if (!string.IsNullOrEmpty(grandDir))
                {
                    cands.Add(Path.Combine(grandDir, "build", "release"));
                    cands.Add(Path.Combine(grandDir, "build"));
                }
            }
            cands.Add(Path.GetFullPath("build\\release"));
            cands.Add(Path.GetFullPath("build"));

            foreach (string dir in cands)
            {
                if (!Directory.Exists(dir)) continue;

                string foundExe = null;
                foreach (string candExe in ed.ExePayloadNames)
                {
                    if (File.Exists(Path.Combine(dir, candExe)))
                    {
                        foundExe = candExe;
                        break;
                    }
                }
                if (foundExe == null) continue;
                if (!File.Exists(Path.Combine(dir, ed.GuestBinName))) continue;

                bool dllsOk = true;
                foreach (string dll in SharedDlls)
                {
                    if (!File.Exists(Path.Combine(dir, dll)))
                    {
                        dllsOk = false;
                        break;
                    }
                }
                if (!dllsOk) continue;

                exeFileName = foundExe;
                return dir;
            }
            return null;
        }

        public static string DetectEditionFromApk(string apkPath)
        {
            if (string.IsNullOrEmpty(apkPath) || !File.Exists(apkPath))
                return null;
            try
            {
                using (ZipArchive apk = ZipFile.OpenRead(apkPath))
                {
                    if (apk.GetEntry("classes.dex") == null)
                        return null;
                    bool hasSo = apk.GetEntry("lib/armeabi/libasphalt5.so") != null;
                    bool hasDataLink = apk.GetEntry("res/raw/datalink.txt") != null;
                    bool hasDataTxt = apk.GetEntry("res/raw/data.txt") != null;
                    bool hasGiSettings = apk.GetEntry("res/raw/gi_settings.xml") != null;
                    bool hasCarrier = apk.GetEntry("res/raw/carrierhttp.xml") != null;

                    if (hasDataTxt || hasGiSettings || !hasSo)
                        return "3.2.4";
                    if (hasSo && hasDataLink)
                        return "3.4.1";
                    if (hasSo && (hasCarrier || !hasDataLink))
                        return "3.3.7";
                }
            }
            catch
            {
            }
            return null;
        }

        private static bool HasCoreDataMarkers(string dir, EditionSpec ed)
        {
            if (string.IsNullOrEmpty(dir) || !Directory.Exists(dir))
                return false;
            string[] common = { "gamecfg.bar", "ia.bar", "oconf.bar", "package_general.bar_001.cnk" };
            foreach (string f in common)
            {
                if (!File.Exists(Path.Combine(dir, f)))
                    return false;
            }
            if (ed.Id == "3.2.4")
            {
                if (!File.Exists(Path.Combine(dir, "raw_000.ogg")))
                    return false;
            }
            return true;
        }

        public static string ResolveDataSourceDir(string rawDir, EditionSpec ed)
        {
            if (string.IsNullOrWhiteSpace(rawDir))
                return null;
            string trimmed = rawDir.Trim().TrimEnd('\\', '/');
            if (!Directory.Exists(trimmed))
                return null;

            List<string> probes = new List<string>();
            probes.Add(trimmed);
            foreach (string sub in ed.NeighborDataNames)
            {
                probes.Add(Path.Combine(trimmed, sub));
            }
            if (ed.Id == "3.2.4")
                probes.Add(Path.Combine(trimmed, "A5 3.2.4", "GloftA5HD"));

            foreach (string cand in probes)
            {
                if (HasCoreDataMarkers(cand, ed))
                    return Path.GetFullPath(cand);
            }
            return null;
        }

        private static void CopyStreamWithProgress(Stream srcStream, long totalBytes, string dst,
                                                   int basePct, int spanPct, string label,
                                                   ManualResetEventSlim cancelFlag,
                                                   Action<int, string> report)
        {
            byte[] buf = new byte[4 * 1024 * 1024];
            long total = totalBytes > 0 ? totalBytes : 1;
            long copied = 0;

            Directory.CreateDirectory(Path.GetDirectoryName(dst));
            using (FileStream fsOut = new FileStream(dst, FileMode.Create, FileAccess.Write, FileShare.None))
            {
                int n;
                DateTime lastReport = DateTime.UtcNow;
                while ((n = srcStream.Read(buf, 0, buf.Length)) > 0)
                {
                    if (cancelFlag != null && cancelFlag.IsSet)
                        throw new OperationCanceledException();
                    fsOut.Write(buf, 0, n);
                    copied += n;
                    DateTime now = DateTime.UtcNow;
                    if (report != null && (copied == total || (now - lastReport).TotalMilliseconds >= 75))
                    {
                        lastReport = now;
                        int pct = basePct + (int)((copied * spanPct) / total);
                        report(pct, string.Format("{0} ({1:0.0} / {2:0.0} MB)...",
                               label, copied / (1024.0 * 1024.0), total / (1024.0 * 1024.0)));
                    }
                }
            }
        }

        private static void CopyFileStreaming(string src, string dst, int basePct, int spanPct,
                                              string label, ManualResetEventSlim cancelFlag,
                                              Action<int, string> report)
        {
            FileInfo fi = new FileInfo(src);
            using (FileStream fsIn = new FileStream(src, FileMode.Open, FileAccess.Read, FileShare.Read))
            {
                CopyStreamWithProgress(fsIn, fi.Length, dst, basePct, spanPct, label, cancelFlag, report);
            }
        }

        private static void CopyPayloadItem(Assembly asm, bool embedded, string fallbackDir,
                                            string resName, string diskName, string dst,
                                            int basePct, int spanPct, string label,
                                            ManualResetEventSlim cancelFlag,
                                            Action<int, string> report)
        {
            if (embedded)
            {
                using (Stream rs = asm.GetManifestResourceStream(PayloadPrefix + resName))
                {
                    if (rs == null)
                        throw new FileNotFoundException("Missing embedded payload resource: " + resName);
                    long len = rs.CanSeek ? rs.Length : 1L;
                    CopyStreamWithProgress(rs, len, dst, basePct, spanPct, label, cancelFlag, report);
                }
            }
            else
            {
                CopyFileStreaming(Path.Combine(fallbackDir, diskName), dst, basePct, spanPct, label, cancelFlag, report);
            }
        }

        private static void CopyArchiveEntry(ZipArchive archive, string[] candidateNames, string dst,
                                             int basePct, int spanPct, string label,
                                             ManualResetEventSlim cancelFlag,
                                             Action<int, string> report)
        {
            ZipArchiveEntry entry = null;
            foreach (string name in candidateNames)
            {
                entry = archive.GetEntry(name);
                if (entry != null) break;
            }
            if (entry == null)
                throw new FileNotFoundException("Missing entry in embedded payload archive: " + candidateNames[0]);
            using (Stream zs = entry.Open())
            {
                CopyStreamWithProgress(zs, entry.Length, dst, basePct, spanPct, label, cancelFlag, report);
            }
        }

        private static void ExtractPayloadFromArchive(Stream archiveStream, EditionSpec ed, string finalDir,
                                                      string installedExe, ManualResetEventSlim cancelFlag,
                                                      Action<int, string> report)
        {
            using (ZipArchive payloadZip = new ZipArchive(archiveStream, ZipArchiveMode.Read))
            {
                CopyArchiveEntry(payloadZip, ed.ExePayloadNames, installedExe,
                                 50, 90, "Installing " + ed.ExeTargetName, cancelFlag, report);
                CopyArchiveEntry(payloadZip, new string[] { ed.GuestBinName },
                                 Path.Combine(finalDir, ed.GuestBinName),
                                 140, 70, "Installing " + ed.GuestBinName, cancelFlag, report);
                for (int i = 0; i < SharedDlls.Length; i++)
                {
                    CopyArchiveEntry(payloadZip, new string[] { SharedDlls[i] },
                                     Path.Combine(finalDir, SharedDlls[i]),
                                     210 + i * 20, 20, "Installing " + SharedDlls[i], cancelFlag, report);
                }
            }
        }

        private static void CreateShortcut(string lnkPath, string targetExe, string args,
                                           string workDir, string description)
        {
            IShellLinkW link = (IShellLinkW)new ShellLink();
            link.SetPath(targetExe);
            if (!string.IsNullOrEmpty(args))
                link.SetArguments(args);
            if (!string.IsNullOrEmpty(workDir))
                link.SetWorkingDirectory(workDir);
            if (!string.IsNullOrEmpty(description))
                link.SetDescription(description);
            link.SetIconLocation(targetExe, 0);

            IPersistFile pf = (IPersistFile)link;
            pf.Save(lnkPath, true);
        }

        public static string RunInstall(InstallJob job, ManualResetEventSlim cancelFlag,
                                        Action<int, string> report)
        {
            EditionSpec ed = job.Edition;
            if (ed == null)
                throw new ArgumentException("Please select an Asphalt 5 edition.");

            if (report != null) report(15, "Validating APK archive for " + ed.ShortTitle + "...");
            if (!File.Exists(job.ApkPath))
                throw new FileNotFoundException("APK file not found: " + job.ApkPath);

            using (ZipArchive apk = ZipFile.OpenRead(job.ApkPath))
            {
                if (apk.GetEntry("classes.dex") == null)
                    throw new InvalidDataException("Selected APK is missing 'classes.dex'.");

                bool hasRaw = false;
                foreach (ZipArchiveEntry e in apk.Entries)
                {
                    if (e.FullName.StartsWith("res/raw/", StringComparison.Ordinal))
                    {
                        hasRaw = true;
                        break;
                    }
                }
                if (!hasRaw)
                    throw new InvalidDataException("Selected APK does not contain Asphalt 5 'res/raw/' resources.");
            }

            string detectedId = DetectEditionFromApk(job.ApkPath);
            if (!string.IsNullOrEmpty(detectedId) &&
                !string.Equals(detectedId, ed.Id, StringComparison.OrdinalIgnoreCase))
            {
                EditionSpec det = FindEditionById(detectedId);
                string detLabel = det != null ? det.ShortTitle : detectedId;
                throw new InvalidDataException(string.Format(
                    "Edition mismatch: selected APK appears to be {0}, but {1} is selected.",
                    detLabel, ed.ShortTitle));
            }

            string resolvedDataDir = null;
            if (!string.IsNullOrWhiteSpace(job.DataDirPath))
            {
                if (report != null) report(35, "Validating game data folder...");
                resolvedDataDir = ResolveDataSourceDir(job.DataDirPath, ed);
                if (resolvedDataDir == null)
                {
                    throw new InvalidDataException(string.Format(
                        "Selected data folder does not contain valid {0} game data (missing gamecfg.bar / package_general.bar_001.cnk{1}).",
                        ed.ShortTitle, ed.Id == "3.2.4" ? " / raw_000.ogg" : ""));
                }
            }
            else if (ed.RequireLocalData)
            {
                throw new ArgumentException(
                    "Asphalt 5 3.2.4 SE requires a local GloftA5HD / gamedata_324 folder because official 3.2.4 servers are offline.");
            }

            Assembly asm = Assembly.GetExecutingAssembly();
            Stream rsrcStream = OpenRsrcArchiveStream();
            bool useRsrcZip = rsrcStream != null;
            bool useZip = !useRsrcZip && HasEmbeddedArchive(asm);
            bool useEmbedded = !useRsrcZip && !useZip && HasEmbeddedPayload(asm, ed);
            string exeName = ed.ExePayloadNames[0];
            string payloadDir = null;
            if (!useRsrcZip && !useZip && !useEmbedded)
            {
                payloadDir = FindPayloadDir(ed, out exeName);
                if (payloadDir == null)
                    throw new DirectoryNotFoundException(
                        string.Format("Could not find embedded payload or runtime files for {0} ({1}, {2}, ANGLE DLLs).",
                                      ed.ShortTitle, ed.ExeTargetName, ed.GuestBinName));
            }

            string finalDir = NormalizeInstallPath(job.DestDir);
            if (string.IsNullOrEmpty(finalDir))
                throw new ArgumentException("Please specify a valid destination directory.");

            string extractDir = Path.Combine(finalDir, ed.ExtractRelDir);
            string dataDestDir = Path.Combine(finalDir, ed.GameDataDir);
            string udDir = Path.Combine(finalDir, ed.UserDataDir);
            Directory.CreateDirectory(finalDir);
            Directory.CreateDirectory(extractDir);
            Directory.CreateDirectory(udDir);
            if (resolvedDataDir != null)
                Directory.CreateDirectory(dataDestDir);

            string installedExe = Path.Combine(finalDir, ed.ExeTargetName);
            if (useRsrcZip)
            {
                using (rsrcStream)
                {
                    ExtractPayloadFromArchive(rsrcStream, ed, finalDir, installedExe, cancelFlag, report);
                }
            }
            else if (useZip)
            {
                using (Stream zipStream = asm.GetManifestResourceStream(PayloadZipResource))
                {
                    if (zipStream == null)
                        throw new FileNotFoundException("Missing embedded payload archive resource.");
                    ExtractPayloadFromArchive(zipStream, ed, finalDir, installedExe, cancelFlag, report);
                }
            }
            else
            {
                CopyPayloadItem(asm, useEmbedded, payloadDir, ed.ExePayloadNames[0], exeName, installedExe,
                                50, 90, "Copying " + ed.ExeTargetName, cancelFlag, report);
                CopyPayloadItem(asm, useEmbedded, payloadDir, ed.GuestBinName, ed.GuestBinName,
                                Path.Combine(finalDir, ed.GuestBinName),
                                140, 70, "Copying " + ed.GuestBinName, cancelFlag, report);
                for (int i = 0; i < SharedDlls.Length; i++)
                {
                    CopyPayloadItem(asm, useEmbedded, payloadDir, SharedDlls[i], SharedDlls[i],
                                    Path.Combine(finalDir, SharedDlls[i]),
                                    210 + i * 20, 20, "Copying " + SharedDlls[i], cancelFlag, report);
                }
            }

            if (report != null) report(275, "Extracting APK assets and manifests...");
            using (ZipArchive apk = ZipFile.OpenRead(job.ApkPath))
            {
                List<ZipArchiveEntry> entries = new List<ZipArchiveEntry>();
                foreach (ZipArchiveEntry e in apk.Entries)
                {
                    if (string.IsNullOrEmpty(e.Name) || e.FullName.EndsWith("/"))
                        continue;
                    if (e.FullName == "classes.dex" ||
                        e.FullName.StartsWith("res/raw/", StringComparison.Ordinal) ||
                        e.FullName.StartsWith("assets/", StringComparison.Ordinal))
                    {
                        entries.Add(e);
                    }
                }
                if (entries.Count == 0)
                    throw new InvalidDataException("No classes.dex or resource entries found inside selected APK.");

                string fullRoot = Path.GetFullPath(extractDir) + Path.DirectorySeparatorChar;
                for (int i = 0; i < entries.Count; i++)
                {
                    if (cancelFlag != null && cancelFlag.IsSet)
                        throw new OperationCanceledException();
                    ZipArchiveEntry entry = entries[i];
                    string rel = entry.FullName.Replace('/', Path.DirectorySeparatorChar);
                    string outPath = Path.GetFullPath(Path.Combine(extractDir, rel));
                    if (!outPath.StartsWith(fullRoot, StringComparison.OrdinalIgnoreCase))
                        throw new InvalidDataException("Blocked unsafe path in APK: " + entry.FullName);
                    Directory.CreateDirectory(Path.GetDirectoryName(outPath));
                    entry.ExtractToFile(outPath, true);
                    if (report != null)
                    {
                        int pct = 275 + ((i + 1) * 165) / entries.Count;
                        report(pct, string.Format("Extracting APK ({0}/{1}): {2}", i + 1, entries.Count, entry.FullName));
                    }
                }
            }

            if (resolvedDataDir != null)
            {
                if (report != null) report(445, "Scanning game data files...");
                string[] srcFiles = Directory.GetFiles(resolvedDataDir, "*", SearchOption.AllDirectories);
                long totalBytes = 0;
                foreach (string sf in srcFiles)
                    totalBytes += new FileInfo(sf).Length;
                if (totalBytes <= 0) totalBytes = 1;

                long copiedBytes = 0;
                byte[] buf = new byte[1024 * 1024];
                string srcRoot = Path.GetFullPath(resolvedDataDir).TrimEnd(Path.DirectorySeparatorChar) + Path.DirectorySeparatorChar;
                string dstRoot = Path.GetFullPath(dataDestDir).TrimEnd(Path.DirectorySeparatorChar) + Path.DirectorySeparatorChar;
                DateTime lastUi = DateTime.UtcNow;

                for (int i = 0; i < srcFiles.Length; i++)
                {
                    if (cancelFlag != null && cancelFlag.IsSet)
                        throw new OperationCanceledException();

                    string sf = Path.GetFullPath(srcFiles[i]);
                    string rel = sf.Substring(srcRoot.Length);
                    string dst = Path.GetFullPath(Path.Combine(dataDestDir, rel));
                    if (!dst.StartsWith(dstRoot, StringComparison.OrdinalIgnoreCase))
                        throw new InvalidDataException("Blocked unsafe data path: " + rel);

                    Directory.CreateDirectory(Path.GetDirectoryName(dst));
                    if (!string.Equals(sf, dst, StringComparison.OrdinalIgnoreCase))
                    {
                        using (FileStream fsIn = new FileStream(sf, FileMode.Open, FileAccess.Read, FileShare.Read))
                        using (FileStream fsOut = new FileStream(dst, FileMode.Create, FileAccess.Write, FileShare.None))
                        {
                            int n;
                            while ((n = fsIn.Read(buf, 0, buf.Length)) > 0)
                            {
                                if (cancelFlag != null && cancelFlag.IsSet)
                                    throw new OperationCanceledException();
                                fsOut.Write(buf, 0, n);
                                copiedBytes += n;
                                DateTime now = DateTime.UtcNow;
                                if (report != null && (now - lastUi).TotalMilliseconds >= 65)
                                {
                                    lastUi = now;
                                    int pct = 450 + (int)((copiedBytes * 520L) / totalBytes);
                                    report(pct, string.Format("Copying game data ({0}/{1} - {2:0.0} / {3:0.0} MB)...",
                                           i + 1, srcFiles.Length,
                                           copiedBytes / (1024.0 * 1024.0), totalBytes / (1024.0 * 1024.0)));
                                }
                            }
                        }
                    }
                }
            }

            if (report != null) report(980, "Creating shortcuts...");
            string dbgShortcut = Path.Combine(finalDir, ed.DebugShortcutName);
            CreateShortcut(dbgShortcut, installedExe, "--debug-log", finalDir,
                           string.Format("Run {0} and save {1} in this folder for bug reports", ed.ShortTitle, ed.DebugLogName));

            if (job.CreateDesktopShortcut)
            {
                string desktop = Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory);
                if (!string.IsNullOrEmpty(desktop))
                {
                    CreateShortcut(Path.Combine(desktop, ed.ShortcutName), installedExe, null,
                                   finalDir, "Play " + ed.ShortTitle);
                }
            }

            if (report != null) report(1000, "Installation complete!");
            return finalDir;
        }
    }

    internal sealed class InstallerForm : Form
    {
        private ComboBox cmbEdition;
        private TextBox txtApk;
        private TextBox txtData;
        private Label lblData;
        private Label lblDataHint;
        private TextBox txtDest;
        private Button btnApk;
        private Button btnData;
        private Button btnDest;
        private Label lblPreview;
        private CheckBox chkDesktop;
        private ProgressBar progressBar;
        private Label lblStatus;
        private Button btnInstall;
        private Button btnCopyPath;
        private Button btnClose;

        private bool updatingDest;
        private bool suppressEditionEvents;
        private bool dataAutoFilled;
        private bool installing;
        private string completedDir;
        private ManualResetEventSlim cancelFlag = new ManualResetEventSlim(false);

        public InstallerForm()
        {
            Text = "Asphalt 5 - Multi-Edition Installer";
            ClientSize = new Size(620, 444);
            FormBorderStyle = FormBorderStyle.FixedDialog;
            MaximizeBox = false;
            StartPosition = FormStartPosition.CenterScreen;
            Font = new Font("Segoe UI", 9F, FontStyle.Regular, GraphicsUnit.Point);
            AutoScaleMode = AutoScaleMode.Dpi;
            try { Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath); } catch { }

            Label lblTitle = new Label();
            lblTitle.Text = "Asphalt 5 - Native PC Setup";
            lblTitle.Font = new Font("Segoe UI", 13F, FontStyle.Bold, GraphicsUnit.Point);
            lblTitle.Location = new Point(20, 14);
            lblTitle.Size = new Size(560, 28);
            Controls.Add(lblTitle);

            Label lblSub = new Label();
            lblSub.Text = "Select an edition, Android APK, optional/offline game data folder, and target install directory.";
            lblSub.Location = new Point(20, 44);
            lblSub.Size = new Size(580, 20);
            Controls.Add(lblSub);

            Label lblEd = new Label();
            lblEd.Text = "Edition:";
            lblEd.Location = new Point(20, 79);
            lblEd.Size = new Size(120, 20);
            Controls.Add(lblEd);

            cmbEdition = new ComboBox();
            cmbEdition.DropDownStyle = ComboBoxStyle.DropDownList;
            cmbEdition.Location = new Point(142, 76);
            cmbEdition.Size = new Size(458, 24);
            foreach (EditionSpec ed in InstallerEngine.Editions)
                cmbEdition.Items.Add(ed);
            cmbEdition.SelectedIndex = 0;
            cmbEdition.SelectedIndexChanged += OnEditionChanged;
            Controls.Add(cmbEdition);

            Label dummyLbl;
            txtApk = AddRow("APK File (.apk):", 116, "", out btnApk, out dummyLbl);
            txtData = AddRow("Data Folder (Opt.):", 156, "", out btnData, out lblData);

            lblDataHint = new Label();
            lblDataHint.ForeColor = SystemColors.GrayText;
            lblDataHint.Location = new Point(142, 182);
            lblDataHint.Size = new Size(458, 18);
            lblDataHint.AutoEllipsis = true;
            Controls.Add(lblDataHint);

            txtDest = AddRow("Install Folder:", 212, "C:\\Games\\Asphalt5", out btnDest, out dummyLbl);

            lblPreview = new Label();
            lblPreview.Text = "Final path: C:\\Games\\Asphalt5";
            lblPreview.Location = new Point(142, 240);
            lblPreview.Size = new Size(458, 20);
            lblPreview.AutoEllipsis = true;
            Controls.Add(lblPreview);

            chkDesktop = new CheckBox();
            chkDesktop.Text = "Create Desktop shortcut";
            chkDesktop.Checked = true;
            chkDesktop.Location = new Point(142, 270);
            chkDesktop.Size = new Size(260, 22);
            Controls.Add(chkDesktop);

            progressBar = new ProgressBar();
            progressBar.Location = new Point(20, 310);
            progressBar.Size = new Size(580, 22);
            progressBar.Minimum = 0;
            progressBar.Maximum = 1000;
            Controls.Add(progressBar);

            lblStatus = new Label();
            lblStatus.Text = "Ready. Supports 3.3.7 HD, 3.4.1, and 3.2.4 SE side-by-side in one folder.";
            lblStatus.Location = new Point(20, 340);
            lblStatus.Size = new Size(580, 20);
            lblStatus.AutoEllipsis = true;
            Controls.Add(lblStatus);

            btnCopyPath = new Button();
            btnCopyPath.Text = "Copy Path";
            btnCopyPath.Location = new Point(20, 392);
            btnCopyPath.Size = new Size(106, 30);
            btnCopyPath.Visible = false;
            btnCopyPath.Click += OnCopyPathClick;
            Controls.Add(btnCopyPath);

            btnInstall = new Button();
            btnInstall.Text = "Install";
            btnInstall.Location = new Point(410, 392);
            btnInstall.Size = new Size(92, 30);
            btnInstall.Click += OnInstallClick;
            AcceptButton = btnInstall;
            Controls.Add(btnInstall);

            btnClose = new Button();
            btnClose.Text = "Close";
            btnClose.Location = new Point(508, 392);
            btnClose.Size = new Size(92, 30);
            btnClose.Click += OnCloseClick;
            Controls.Add(btnClose);

            btnApk.Click += delegate { BrowseApk(); };
            btnData.Click += delegate { BrowseDataFolder(); };
            btnDest.Click += delegate { BrowseDestFolder(); };
            txtData.TextChanged += delegate { dataAutoFilled = false; };
            txtDest.TextChanged += delegate { if (!updatingDest) UpdateDestPreview(); };
            FormClosing += OnFormClosing;

            UpdateEditionUi();
        }

        private TextBox AddRow(string labelText, int y, string defaultVal, out Button btn, out Label lblOut)
        {
            lblOut = new Label();
            lblOut.Text = labelText;
            lblOut.Location = new Point(20, y + 3);
            lblOut.Size = new Size(120, 20);
            Controls.Add(lblOut);

            TextBox tb = new TextBox();
            tb.Text = defaultVal;
            tb.Location = new Point(142, y);
            tb.Size = new Size(360, 23);
            Controls.Add(tb);

            btn = new Button();
            btn.Text = "Browse...";
            btn.Location = new Point(510, y - 1);
            btn.Size = new Size(90, 25);
            Controls.Add(btn);
            return tb;
        }

        private EditionSpec SelectedEdition
        {
            get { return cmbEdition.SelectedItem as EditionSpec; }
        }

        private void OnEditionChanged(object sender, EventArgs e)
        {
            UpdateEditionUi();
            if (!suppressEditionEvents && !string.IsNullOrWhiteSpace(txtApk.Text))
            {
                if (dataAutoFilled)
                {
                    txtData.Text = "";
                    dataAutoFilled = false;
                }
                AutoFillDataNeighbors(Path.GetDirectoryName(txtApk.Text.Trim()));
            }
        }

        private void UpdateEditionUi()
        {
            EditionSpec ed = SelectedEdition;
            if (ed == null) return;
            lblData.Text = ed.DataLabel;
            lblDataHint.Text = ed.DataHint;
            lblStatus.Text = string.Format("Ready ({0}). \"{1}\" will be created in the game folder.",
                                           ed.ShortTitle, ed.DebugShortcutName);
        }

        private void BrowseApk()
        {
            using (OpenFileDialog dlg = new OpenFileDialog())
            {
                dlg.Title = "Select Asphalt 5 APK File";
                dlg.Filter = "Android APK (*.apk)|*.apk|All Files (*.*)|*.*";
                if (dlg.ShowDialog(this) == DialogResult.OK)
                {
                    txtApk.Text = dlg.FileName;
                    string detected = InstallerEngine.DetectEditionFromApk(dlg.FileName);
                    if (!string.IsNullOrEmpty(detected))
                    {
                        suppressEditionEvents = true;
                        for (int i = 0; i < cmbEdition.Items.Count; i++)
                        {
                            EditionSpec item = cmbEdition.Items[i] as EditionSpec;
                            if (item != null && item.Id == detected)
                            {
                                cmbEdition.SelectedIndex = i;
                                break;
                            }
                        }
                        suppressEditionEvents = false;
                        UpdateEditionUi();
                    }
                    if (dataAutoFilled)
                    {
                        txtData.Text = "";
                        dataAutoFilled = false;
                    }
                    AutoFillDataNeighbors(Path.GetDirectoryName(dlg.FileName));
                }
            }
        }

        private void AutoFillDataNeighbors(string apkDir)
        {
            EditionSpec ed = SelectedEdition;
            if (ed == null || string.IsNullOrEmpty(apkDir)) return;
            if (!string.IsNullOrWhiteSpace(txtData.Text)) return;

            string resolved = InstallerEngine.ResolveDataSourceDir(apkDir, ed);
            if (resolved == null)
            {
                string parent = Path.GetDirectoryName(apkDir);
                if (!string.IsNullOrEmpty(parent))
                    resolved = InstallerEngine.ResolveDataSourceDir(parent, ed);
            }
            if (!string.IsNullOrEmpty(resolved))
            {
                txtData.Text = resolved;
                dataAutoFilled = true;
            }
        }

        private void BrowseDataFolder()
        {
            EditionSpec ed = SelectedEdition;
            using (FolderBrowserDialog dlg = new FolderBrowserDialog())
            {
                dlg.Description = ed != null
                    ? string.Format("Select Game Data Folder for {0} (e.g. {1})", ed.ShortTitle, ed.NeighborDataNames[0])
                    : "Select Asphalt 5 Game Data Folder";
                dlg.ShowNewFolderButton = false;
                string cur = txtData.Text.Trim();
                if (!string.IsNullOrEmpty(cur) && Directory.Exists(cur))
                    dlg.SelectedPath = cur;
                else if (!string.IsNullOrWhiteSpace(txtApk.Text))
                {
                    string apkDir = Path.GetDirectoryName(txtApk.Text.Trim());
                    if (!string.IsNullOrEmpty(apkDir) && Directory.Exists(apkDir))
                        dlg.SelectedPath = apkDir;
                }
                if (dlg.ShowDialog(this) == DialogResult.OK)
                {
                    txtData.Text = dlg.SelectedPath;
                    dataAutoFilled = false;
                }
            }
        }

        private void BrowseDestFolder()
        {
            using (FolderBrowserDialog dlg = new FolderBrowserDialog())
            {
                dlg.Description = "Select Install Base Folder (Asphalt5 will be added)";
                dlg.ShowNewFolderButton = true;
                string cur = txtDest.Text.Trim();
                if (!string.IsNullOrEmpty(cur) && Directory.Exists(cur))
                    dlg.SelectedPath = cur;
                if (dlg.ShowDialog(this) == DialogResult.OK)
                {
                    updatingDest = true;
                    txtDest.Text = InstallerEngine.NormalizeInstallPath(dlg.SelectedPath);
                    updatingDest = false;
                    UpdateDestPreview();
                }
            }
        }

        private void UpdateDestPreview()
        {
            string norm = InstallerEngine.NormalizeInstallPath(txtDest.Text);
            lblPreview.Text = string.IsNullOrEmpty(norm)
                ? "Final path: (select a folder)"
                : "Final path: " + norm;
        }

        private void SetBusy(bool busy)
        {
            installing = busy;
            Control[] inputs = { cmbEdition, txtApk, btnApk, txtData, btnData,
                                 txtDest, btnDest, chkDesktop, btnInstall };
            foreach (Control c in inputs)
                c.Enabled = !busy;
            btnClose.Text = busy ? "Cancel" : "Close";
        }

        private void OnInstallClick(object sender, EventArgs e)
        {
            if (installing) return;
            EditionSpec ed = SelectedEdition;
            if (ed == null || string.IsNullOrWhiteSpace(txtApk.Text) || string.IsNullOrWhiteSpace(txtDest.Text))
            {
                MessageBox.Show(this, "Please select the edition, APK file, and installation folder.",
                                "Asphalt 5 Setup", MessageBoxButtons.OK, MessageBoxIcon.Warning);
                return;
            }
            if (ed.RequireLocalData && string.IsNullOrWhiteSpace(txtData.Text))
            {
                MessageBox.Show(this,
                                "Asphalt 5 3.2.4 SE requires a local GloftA5HD / gamedata_324 data folder because Gameloft's 3.2.4 servers are offline.",
                                "Asphalt 5 Setup", MessageBoxButtons.OK, MessageBoxIcon.Warning);
                return;
            }

            string normalized = InstallerEngine.NormalizeInstallPath(txtDest.Text);
            updatingDest = true;
            txtDest.Text = normalized;
            updatingDest = false;
            UpdateDestPreview();

            InstallJob job = new InstallJob();
            job.Edition = ed;
            job.ApkPath = txtApk.Text.Trim();
            job.DataDirPath = txtData.Text.Trim();
            job.DestDir = normalized;
            job.CreateDesktopShortcut = chkDesktop.Checked;

            cancelFlag.Reset();
            btnCopyPath.Visible = false;
            progressBar.Value = 0;
            SetBusy(true);

            Thread t = new Thread(delegate()
            {
                string resultDir = null;
                Exception error = null;
                try
                {
                    resultDir = InstallerEngine.RunInstall(job, cancelFlag, delegate(int pct, string text)
                    {
                        if (IsDisposed) return;
                        try
                        {
                            BeginInvoke((MethodInvoker)delegate
                            {
                                if (pct >= 0 && pct <= 1000) progressBar.Value = pct;
                                lblStatus.Text = text ?? "";
                            });
                        }
                        catch { }
                    });
                }
                catch (Exception ex)
                {
                    error = ex;
                }

                if (IsDisposed) return;
                try
                {
                    BeginInvoke((MethodInvoker)delegate
                    {
                        SetBusy(false);
                        if (error == null && !string.IsNullOrEmpty(resultDir))
                        {
                            completedDir = resultDir;
                            btnCopyPath.Visible = true;
                            progressBar.Value = 1000;
                            lblStatus.Text = "Installation complete!";
                            string extraNote = string.IsNullOrWhiteSpace(job.DataDirPath)
                                ? "\n\nWhen you launch the game, the built-in Gameloft downloader will fetch game data automatically."
                                : "";
                            MessageBox.Show(this,
                                string.Format("{0} installed cleanly to:\n{1}\n\nExecutable: {2}\nDebug shortcut: {3}{4}",
                                              ed.ShortTitle, resultDir, ed.ExeTargetName, ed.DebugShortcutName, extraNote),
                                "Installation Complete", MessageBoxButtons.OK, MessageBoxIcon.Information);
                        }
                        else if (error is OperationCanceledException)
                        {
                            progressBar.Value = 0;
                            lblStatus.Text = "Installation cancelled.";
                        }
                        else
                        {
                            progressBar.Value = 0;
                            lblStatus.Text = "Installation failed.";
                            MessageBox.Show(this, error != null ? error.Message : "Unknown error",
                                            "Asphalt 5 Setup Error", MessageBoxButtons.OK, MessageBoxIcon.Error);
                        }
                    });
                }
                catch { }
            });
            t.IsBackground = true;
            t.SetApartmentState(ApartmentState.STA);
            t.Start();
        }

        private void OnCopyPathClick(object sender, EventArgs e)
        {
            if (!string.IsNullOrEmpty(completedDir))
            {
                Clipboard.SetText(completedDir);
                lblStatus.Text = "Copied path: " + completedDir;
            }
        }

        private void OnCloseClick(object sender, EventArgs e)
        {
            if (installing)
            {
                cancelFlag.Set();
                lblStatus.Text = "Cancelling...";
            }
            else
            {
                Close();
            }
        }

        private void OnFormClosing(object sender, FormClosingEventArgs e)
        {
            if (installing)
            {
                cancelFlag.Set();
                e.Cancel = true;
            }
        }
    }

    internal static class Program
    {
        private static int RunCli(string[] args)
        {
            string edId = "3.3.7", apk = "", data = "", dest = "";
            bool desktopShortcut = false;
            bool quiet = false;
            for (int i = 0; i < args.Length; i++)
            {
                string a = args[i];
                if ((a == "--edition" || a == "-edition") && i + 1 < args.Length) edId = args[++i];
                else if ((a == "--apk" || a == "-apk") && i + 1 < args.Length) apk = args[++i];
                else if ((a == "--data" || a == "-data") && i + 1 < args.Length) data = args[++i];
                else if ((a == "--dest" || a == "-dest") && i + 1 < args.Length) dest = args[++i];
                else if (a == "--shortcut") desktopShortcut = true;
                else if (a == "--no-shortcut") desktopShortcut = false;
                else if (a == "--quiet" || a == "-q") quiet = true;
            }

            EditionSpec ed = InstallerEngine.FindEditionById(edId);
            if (ed == null || string.IsNullOrEmpty(apk) || string.IsNullOrEmpty(dest))
            {
                Console.Error.WriteLine("Usage: Asphalt5_Installer.exe [--edition 3.3.7|3.4.1|3.2.4 --apk <path> [--data <dir>] --dest <dir> [--shortcut] [--quiet]]");
                return 2;
            }

            InstallJob job = new InstallJob();
            job.Edition = ed;
            job.ApkPath = apk;
            job.DataDirPath = data;
            job.DestDir = dest;
            job.CreateDesktopShortcut = desktopShortcut;

            ManualResetEventSlim cancel = new ManualResetEventSlim(false);
            try
            {
                string outDir = InstallerEngine.RunInstall(job, cancel, delegate(int pct, string msg)
                {
                    if (!quiet)
                        Console.WriteLine("[{0,4}/1000] {1}", pct, msg);
                });
                Console.WriteLine("INSTALLED: {0} -> {1}", ed.ShortTitle, outDir);
                return 0;
            }
            catch (Exception ex)
            {
                Console.Error.WriteLine("ERROR: " + ex.Message);
                return 1;
            }
        }

        [STAThread]
        private static int Main(string[] args)
        {
            if (args != null && args.Length > 0)
                return RunCli(args);

            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            Application.Run(new InstallerForm());
            return 0;
        }
    }
}
