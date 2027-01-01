// NXDrop Saves for PC: what a save file is, and where emulators keep theirs. No windows here, so that all of it can be tested.
// Only the language of the compiler that every Windows has built in (C# 5).
// SPDX-License-Identifier: GPL-2.0-only
using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Text;
using System.Text.RegularExpressions;

namespace NXDropPc {

// Something the person at the PC can do something about. The text goes on the screen as it is.
public class Trouble : Exception { public Trouble(string s) : base(s) { } }

// The same lines that NXDrop writes into the comment of its ZIP files.
public class Note {
    public string Game = "", User = "", Stamp = "", Console = "";
    public ulong App, UserA, UserB, Owner;
    public int Type = 1, Index;                 // 1: a user's save, 3: one for the whole console
    public ulong Data, Journal;
    public bool Before;

    static string Line(string k, string v) {
        var b = new StringBuilder();
        foreach (char c in v ?? "") b.Append(c < 32 ? ' ' : c);
        return k + "=" + b + "\n";
    }
    public string Text() {
        return "NXDrop save 1\n" + Line("game", Game) + Line("app", App.ToString("X16")) + Line("type", Type.ToString()) + Line("index", Index.ToString()) + Line("user", User) +
            Line("uid", UserA.ToString("X16") + UserB.ToString("X16")) + Line("stamp", Stamp) + Line("console", Console) + Line("data", Data.ToString()) + Line("journal", Journal.ToString()) +
            Line("owner", Owner.ToString("X16")) + Line("before", Before ? "1" : "0");
    }
    public static Note Parse(string s) {
        if (s == null || !s.StartsWith("NXDrop save ", StringComparison.Ordinal)) return null;
        var v = new Dictionary<string, string>();
        foreach (var l in s.Split('\n')) { int i = l.IndexOf('='); if (i > 0 && !v.ContainsKey(l.Substring(0, i))) v[l.Substring(0, i)] = l.Substring(i + 1, Math.Min(200, l.Length - i - 1)); }
        Func<string, string> get = k => v.ContainsKey(k) ? v[k] : "";
        var n = new Note { Game = get("game"), User = get("user"), Stamp = get("stamp"), Console = get("console"), Before = get("before") == "1" };
        if (!Hex(get("app"), out n.App) || n.App >> 56 != 1) return null;
        string u = get("uid");
        if (u.Length == 32) { Hex(u.Substring(0, 16), out n.UserA); Hex(u.Substring(16), out n.UserB); }
        int.TryParse(get("type"), out n.Type);
        int.TryParse(get("index"), out n.Index);
        ulong.TryParse(get("data"), out n.Data);
        ulong.TryParse(get("journal"), out n.Journal);
        Hex(get("owner"), out n.Owner);
        return n.Type == 1 || n.Type == 3 ? n : null;
    }
    public static bool Hex(string s, out ulong v) {
        v = 0;
        return s != null && s.Length == 16 && ulong.TryParse(s, NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out v);
    }
}

public static class Words {
    public static string Stamp(DateTime t) { return t.ToString("yyyyMMdd'T'HHmmss", CultureInfo.InvariantCulture); }
    public static string When(DateTime t) { return Lang.Code == "en" ? t.ToString("MMMM d, yyyy, h:mm tt", CultureInfo.InvariantCulture) : Lang.T("{1} {2}, {3}", Lang.T(t.ToString("MMMM", CultureInfo.InvariantCulture)), t.Day, t.Year) + ", " + t.ToString("H:mm", CultureInfo.InvariantCulture); }
    public static string Size(long n) {
        if (n < 1024) return n + " " + Lang.T("B");
        if (n < 1024 * 1024) return (n / 1024.0).ToString("0", CultureInfo.InvariantCulture) + " " + Lang.T("KB");
        return (n / 1024.0 / 1024.0).ToString(n < 10 * 1024 * 1024 ? "0.0" : "0", CultureInfo.InvariantCulture).Replace(".", Lang.T(".")) + " " + Lang.T("MB");
    }
    static readonly Regex Reserved = new Regex(@"^(con|prn|aux|nul|com\d|lpt\d)(\.|$)", RegexOptions.IgnoreCase);
    // A game's or a user's name as part of a file name.
    public static string FileName(string s) {
        var b = new StringBuilder();
        foreach (char c in s ?? "") if (c >= 32 && c != '\u2122' && c != '\u00AE' && c != '\u00A9' && b.Length < 90) b.Append("\\/:*?\"<>|".IndexOf(c) >= 0 ? ' ' : c);
        string r = b.ToString().Trim().TrimEnd('.', ' ');
        return r.Length == 0 || Reserved.IsMatch(r) ? "Game" : r;
    }
    // "Zebra, Anna [01007EF00011E000].zip" from the drive "Game Saves"
    public static bool FromFileName(string file, out ulong app, out string game, out string user) {
        app = 0; game = user = "";
        var m = Regex.Match(file, @"^(.*), ([^,]*) \[([0-9A-Fa-f]{16})\]");
        if (!m.Success || !Note.Hex(m.Groups[3].Value, out app)) return false;
        game = m.Groups[1].Value; user = m.Groups[2].Value;
        return true;
    }
}

// A ZIP file with a save in it.
public static class SaveZip {
    public const long Most = 4L * 1024 * 1024 * 1024;
    const string SizeFile = Known.SizeFile;
    public class Item { public string Name; public uint Crc; public long Size; public bool Folder { get { return Name.EndsWith("/"); } } }

    static readonly uint[] table = Enumerable.Range(0, 256).Select(i => { uint c = (uint)i; for (int k = 0; k < 8; k++) c = (c & 1) != 0 ? 0xEDB88320 ^ c >> 1 : c >> 1; return c; }).ToArray();
    static uint Crc(uint c, byte[] b, int n) { c = ~c; for (int i = 0; i < n; i++) c = table[(c ^ b[i]) & 0xFF] ^ c >> 8; return ~c; }

    // The list at the end of the file, with comment and check sums, which Windows' own ZIP part doesn't hand out.
    public static List<Item> Directory(string path, out string comment) {
        using (var f = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite)) {
            int n = (int)Math.Min(f.Length, 22 + 65535);
            var b = new byte[n];
            f.Seek(-n, SeekOrigin.End);
            Fill(f, b);
            for (int i = n - 22; i >= 0; i--) {
                if (BitConverter.ToUInt32(b, i) != 0x06054B50 || i + 22 + BitConverter.ToUInt16(b, i + 20) != n) continue;
                comment = Encoding.UTF8.GetString(b, i + 22, n - i - 22);
                int count = BitConverter.ToUInt16(b, i + 10);
                uint size = BitConverter.ToUInt32(b, i + 12), at = BitConverter.ToUInt32(b, i + 16);
                if (count == 0xFFFF || (long)at + size > f.Length || size > 64 * 1024 * 1024) break;
                var d = new byte[size];
                f.Seek(at, SeekOrigin.Begin);
                Fill(f, d);
                var r = new List<Item>();
                for (int p = 0; r.Count < count;) {
                    if (p + 46 > d.Length || BitConverter.ToUInt32(d, p) != 0x02014B50) throw new Trouble(Lang.T("This ZIP file is damaged."));
                    int name = BitConverter.ToUInt16(d, p + 28), extra = BitConverter.ToUInt16(d, p + 30), text = BitConverter.ToUInt16(d, p + 32);
                    if (p + 46 + name > d.Length) throw new Trouble(Lang.T("This ZIP file is damaged."));
                    r.Add(new Item { Name = Encoding.UTF8.GetString(d, p + 46, name), Crc = BitConverter.ToUInt32(d, p + 16), Size = BitConverter.ToUInt32(d, p + 24) });
                    p += 46 + name + extra + text;
                }
                return r;
            }
        }
        throw new Trouble(Lang.T("This is no ZIP file, or it isn't complete."));
    }
    static void Fill(Stream f, byte[] b) { for (int at = 0; at < b.Length;) { int k = f.Read(b, at, b.Length - at); if (k <= 0) throw new Trouble(Lang.T("This ZIP file is damaged.")); at += k; } }

    public static Note Read(string path) {
        string comment;
        var items = Directory(path, out comment);
        var n = Note.Parse(comment);
        if (n == null) throw new Trouble(Lang.T("This ZIP file was not made by NXDrop, so it isn't clear which game it belongs to."));
        Check(items);
        return n;
    }
    static readonly Regex Bad = new Regex("[\\x00-\\x1F\\\\:*?\"<>|]");
    static void Check(List<Item> items) {
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        long all = 0;
        foreach (var i in items) {
            string n = i.Name.TrimEnd('/');
            foreach (string part in n.Split('/'))
                if (part.Length == 0 || part == "." || part == ".." || Bad.IsMatch(part) || part.EndsWith(".") || part.EndsWith(" ")) throw new Trouble(Lang.T("The save has a file with a name that Windows can't store: \"{}\"", i.Name));
            if (!seen.Add(n)) throw new Trouble(Lang.T("The ZIP file has \"{}\" twice.", n));
            all += i.Size;
        }
        if (!items.Any(i => !i.Folder)) throw new Trouble(Lang.T("There is no save in this file"));
        if (all > Most) throw new Trouble(Lang.T("This is no save. Unpacked it would need {}", Words.Size(all)));
    }

    // Everything into a new folder, and every file compared with its check sum.
    public static void Unpack(string path, string folder) {
        string comment;
        var items = Directory(path, out comment);
        Check(items);
        string root = Path.GetFullPath(folder).TrimEnd(Path.DirectorySeparatorChar) + Path.DirectorySeparatorChar;
        System.IO.Directory.CreateDirectory(root);
        using (var z = new ZipArchive(new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite), ZipArchiveMode.Read)) {
            if (z.Entries.Count != items.Count) throw new Trouble(Lang.T("This ZIP file is damaged."));
            var b = new byte[128 * 1024];
            for (int i = 0; i < items.Count; i++) {
                string to = Path.GetFullPath(Path.Combine(root, items[i].Name.Replace('/', Path.DirectorySeparatorChar)));
                if (!to.StartsWith(root, StringComparison.Ordinal)) throw new Trouble(Lang.T("This ZIP file is damaged."));
                if (items[i].Folder) { System.IO.Directory.CreateDirectory(to); continue; }
                System.IO.Directory.CreateDirectory(Path.GetDirectoryName(to));
                uint crc = 0;
                long all = 0;
                try {
                    using (var from = z.Entries[i].Open())
                    using (var f = new FileStream(to, FileMode.CreateNew))
                        for (int k; (k = from.Read(b, 0, b.Length)) > 0;) { crc = Crc(crc, b, k); all += k; if (all > items[i].Size) break; f.Write(b, 0, k); }
                } catch (InvalidDataException) { all = -1; }
                if (all != items[i].Size || crc != items[i].Crc) throw new Trouble(Lang.T("The file is damaged (\"{}\")", items[i].Name));
            }
        }
    }

    public static void Pack(string folder, Note n, string to) {
        string part = to + ".part";
        File.Delete(part);
        string root = Path.GetFullPath(folder).TrimEnd(Path.DirectorySeparatorChar) + Path.DirectorySeparatorChar;
        int files = 0;
        using (var z = new ZipArchive(new FileStream(part, FileMode.CreateNew), ZipArchiveMode.Create)) {
            foreach (string d in System.IO.Directory.GetDirectories(root, "*", SearchOption.AllDirectories).OrderBy(x => x, StringComparer.Ordinal))
                z.CreateEntry(d.Substring(root.Length).Replace(Path.DirectorySeparatorChar, '/') + "/");
            foreach (string f in System.IO.Directory.GetFiles(root, "*", SearchOption.AllDirectories).OrderBy(x => x, StringComparer.Ordinal)) {
                if (Path.GetFileName(f) == SizeFile) continue;
                files++;
                using (var from = new FileStream(f, FileMode.Open, FileAccess.Read, FileShare.ReadWrite))
                using (var o = z.CreateEntry(f.Substring(root.Length).Replace(Path.DirectorySeparatorChar, '/'), CompressionLevel.Fastest).Open()) from.CopyTo(o);
            }
        }
        if (files == 0) { File.Delete(part); throw new Trouble(Lang.T("The save is empty")); }
        // The comment is the very end of the file: its length, then the text.
        var c = Encoding.UTF8.GetBytes(n.Text());
        using (var f = new FileStream(part, FileMode.Open)) {
            f.Seek(-2, SeekOrigin.End);
            f.WriteByte((byte)c.Length); f.WriteByte((byte)(c.Length >> 8));
            f.Write(c, 0, c.Length);
        }
        Read(part);
        File.Delete(to);
        File.Move(part, to);
    }

    public static bool IsSizeFile(string path) { return Path.GetFileName(path) == SizeFile; }
}

// ---- emulators ----

// The only place with names. The program needs them to find the saves on this PC, and to see whether something is open that
// would overwrite them. NXDrop contains no emulator, and doesn't say where to get one.
public static class Known {
    public static readonly string[] Folders = { "Ryujinx", "Ryujinx-LDN", "eden", "citron", "sudachi", "suyu", "torzu", "yuzu", "yuzu-early-access" };
    public static readonly string[] TwoStates = { "Ryujinx" }, ByUser = { "yuzu", "eden", "citron", "sudachi", "suyu", "torzu" };
    public const string SizeFile = ".yuzu_save_size";
}

public class EmuUser { public ulong A, B; public string Name; }
public class EmuSave {
    public ulong App;
    public int Type = 1, Index;
    public EmuUser User;                        // null: for the whole console
    public string Folder;                       // the files themselves
    public string Home;                         // TwoStates: the folder with 0 and 1 in it
    public string Game = "";
    public DateTime Changed;
    public long Bytes;
    public int Files;
    public ulong Data, Journal, Owner;
}

public abstract class Emulator {
    public string Name, Root;
    public abstract List<EmuUser> Users();
    public abstract List<EmuSave> Saves();
    // Where a save from the Switch may go. More than one: the person chooses. None: Trouble says what to do.
    public abstract List<EmuSave> Places(Note n);
    protected abstract void Swap(string fresh, EmuSave to, string aside);
    protected abstract string Temp { get; }     // on the same disk, outside of what the emulator reads
    public abstract string[] Programs { get; }

    public Func<IEnumerable<string>> Running = () => System.Diagnostics.Process.GetProcesses().Select(p => { try { return p.ProcessName; } catch (Exception) { return ""; } });
    public void MustBeClosed() {
        foreach (string p in Running()) if (Programs.Any(x => p.StartsWith(x, StringComparison.OrdinalIgnoreCase))) throw new Trouble(Lang.T("Close {} first. While it is open it could overwrite the save.", Name));
    }

    // Puts a ZIP file in. What was there goes into a ZIP file of its own first. Returns that file, or null if there was nothing.
    public string Put(string zip, EmuSave to, string backups) {
        MustBeClosed();
        SaveZip.Read(zip);
        string work = Path.Combine(Temp, "nxdrop-" + Guid.NewGuid().ToString("N").Substring(0, 8)), fresh = Path.Combine(work, "new"), kept = null;
        try {
            SaveZip.Unpack(zip, fresh);
            if (Directory.Exists(to.Folder) && Directory.GetFiles(to.Folder, "*", SearchOption.AllDirectories).Any(f => !SaveZip.IsSizeFile(f))) {
                string dir = Path.Combine(backups, Name, Words.FileName(to.Game.Length > 0 ? to.Game : "Game") + " [" + to.App.ToString("X16") + "]");
                Directory.CreateDirectory(dir);
                kept = Free(Path.Combine(dir, (to.User == null ? "All users" : Words.FileName(to.User.Name)) + ", " + DateTime.Now.ToString("yyyy-MM-dd, h.mm.ss tt", CultureInfo.InvariantCulture) + ".zip"));
                var n = NoteOf(to);
                n.Before = true;
                SaveZip.Pack(to.Folder, n, kept);
            }
            MustBeClosed();
            Swap(fresh, to, Path.Combine(work, "old"));
        } finally {
            try { Directory.Delete(work, true); } catch (IOException) { } catch (UnauthorizedAccessException) { }
        }
        return kept;
    }
    static string Free(string p) { string r = p; for (int i = 2; File.Exists(r); i++) r = p.Substring(0, p.Length - 4) + " (" + i + ").zip"; return r; }

    public Note NoteOf(EmuSave s) {
        return new Note { App = s.App, Type = s.Type, Index = s.Index, Game = s.Game, User = s.User == null ? "" : s.User.Name, UserA = s.User == null ? 0 : s.User.A, UserB = s.User == null ? 0 : s.User.B,
            Stamp = Words.Stamp(s.Changed), Console = Name, Data = s.Data, Journal = s.Journal, Owner = s.Owner };
    }
    public string Get(EmuSave s, string folder) {
        MustBeClosed();
        Directory.CreateDirectory(folder);
        string to = Path.Combine(folder, Words.FileName(s.Game.Length > 0 ? s.Game : "Game") + ", " + (s.User == null ? "All users" : Words.FileName(s.User.Name)) + " [" + s.App.ToString("X16") + "].zip");
        SaveZip.Pack(s.Folder, NoteOf(s), to);
        return to;
    }

    protected static void Measure(EmuSave s) {
        if (!Directory.Exists(s.Folder)) return;
        foreach (string f in Directory.GetFiles(s.Folder, "*", SearchOption.AllDirectories)) {
            if (SaveZip.IsSizeFile(f)) continue;
            var i = new FileInfo(f);
            s.Files++; s.Bytes += i.Length;
            if (i.LastWriteTime > s.Changed) s.Changed = i.LastWriteTime;
        }
    }

    // Is this folder, or one that is usually around or in it, the home of an emulator?
    public static Emulator At(string folder, string name) {
        foreach (string r in new[] { folder, Path.Combine(folder, "portable"), Path.Combine(folder, "user"), Path.GetDirectoryName(folder) ?? folder }) {
            if (Directory.Exists(Path.Combine(r, "bis", "user", "save"))) return new TwoStates { Root = r, Name = name ?? Nice(Path.GetFileName(r.TrimEnd('\\', '/'))) };
            if (Directory.Exists(Path.Combine(r, "nand", "user", "save")) || Directory.Exists(Path.Combine(r, "nand", "system", "save"))) return new ByUser { Root = r, Name = name ?? Nice(Path.GetFileName(r.TrimEnd('\\', '/'))) };
        }
        return null;
    }
    static string Nice(string s) { return string.IsNullOrEmpty(s) || s.Equals("user", StringComparison.OrdinalIgnoreCase) || s.Equals("portable", StringComparison.OrdinalIgnoreCase) ? "Emulator" : char.ToUpperInvariant(s[0]) + s.Substring(1); }
    public static List<Emulator> Find(string appData, IEnumerable<string> further) {
        var r = new List<Emulator>();
        foreach (var x in Known.Folders) {
            string p = Path.Combine(appData, x);
            var e = Directory.Exists(p) ? At(p, Nice(x)) : null;
            if (e != null && e.Root == p) r.Add(e);
        }
        foreach (string p in further) { var e = Directory.Exists(p) ? At(p, null) : null; if (e != null && !r.Any(o => string.Equals(o.Root, e.Root, StringComparison.OrdinalIgnoreCase))) r.Add(e); }
        return r;
    }
}

// Every save is a folder with a running number. "0" holds what counts, "1" the state while a game is running, and
// ExtraData0 says whose it is. The list of all saves is a file of its own that only the emulator may write: a save that
// isn't there yet has to be made by the game.
public class TwoStates : Emulator {
    public override string[] Programs { get { return Known.TwoStates; } }
    protected override string Temp { get { return Path.Combine(Root, "bis", "user"); } }
    public override List<EmuUser> Users() {
        var r = new List<EmuUser>();
        string p = Path.Combine(Root, "system", "Profiles.json");
        if (!File.Exists(p)) return r;
        foreach (Match m in Regex.Matches(File.ReadAllText(p), "\"user_id\"\\s*:\\s*\"([0-9a-fA-F]{32})\"\\s*,\\s*\"name\"\\s*:\\s*\"((?:[^\"\\\\]|\\\\.)*)\"")) {
            var u = new EmuUser { Name = Json(m.Groups[2].Value) };
            Note.Hex(m.Groups[1].Value.Substring(0, 16), out u.A); Note.Hex(m.Groups[1].Value.Substring(16), out u.B);
            r.Add(u);
        }
        return r;
    }
    static string Json(string s) { return Regex.Replace(s, @"\\(u([0-9a-fA-F]{4})|.)", m => m.Groups[2].Success ? ((char)Convert.ToInt32(m.Groups[2].Value, 16)).ToString() : m.Groups[1].Value); }
    string Title(ulong app) {
        string p = Path.Combine(Root, "games", app.ToString("x16"), "gui", "metadata.json");
        try { if (File.Exists(p)) { var m = Regex.Match(File.ReadAllText(p), "\"title\"\\s*:\\s*\"((?:[^\"\\\\]|\\\\.)*)\""); if (m.Success) return Json(m.Groups[1].Value); } } catch (IOException) { }
        return "";
    }
    public override List<EmuSave> Saves() {
        var r = new List<EmuSave>();
        var users = Users();
        string all = Path.Combine(Root, "bis", "user", "save");
        if (!Directory.Exists(all)) return r;
        foreach (string home in Directory.GetDirectories(all)) {
            string e = Path.Combine(home, "ExtraData0");
            if (!File.Exists(e)) e = Path.Combine(home, "ExtraData1");
            byte[] x;
            try { x = File.Exists(e) ? File.ReadAllBytes(e) : new byte[0]; } catch (IOException) { continue; }
            if (x.Length < 0x70) continue;
            var s = new EmuSave { App = BitConverter.ToUInt64(x, 0), Type = x[0x20], Index = BitConverter.ToUInt16(x, 0x22), Home = home, Folder = Path.Combine(home, "0"),
                Owner = BitConverter.ToUInt64(x, 0x40), Data = BitConverter.ToUInt64(x, 0x58), Journal = BitConverter.ToUInt64(x, 0x60) };
            if (s.App >> 56 != 1 || (s.Type != 1 && s.Type != 3)) continue;
            if (s.Type == 1) {
                ulong a = BitConverter.ToUInt64(x, 8), b = BitConverter.ToUInt64(x, 16);
                s.User = users.FirstOrDefault(u => u.A == a && u.B == b) ?? new EmuUser { A = a, B = b, Name = "Unknown user" };
            }
            s.Game = Title(s.App);
            s.Changed = Directory.GetLastWriteTime(home);
            Measure(s);
            r.Add(s);
        }
        return r;
    }
    public override List<EmuSave> Places(Note n) {
        var r = Saves().Where(s => s.App == n.App && s.Type == n.Type && s.Index == n.Index).ToList();
        if (r.Count == 0) throw new Trouble(Lang.T("{1} has no save of {2} yet. Start the game in {1} until it has saved once, close {1}, then try again.", Name, n.Game.Length > 0 ? n.Game : Lang.T("this game")));
        return r;
    }
    protected override void Swap(string fresh, EmuSave to, string aside) {
        Directory.CreateDirectory(aside);
        string second = fresh + "1";
        Files.Copy(fresh, second);
        string zero = Path.Combine(to.Home, "0"), one = Path.Combine(to.Home, "1"), half = Path.Combine(to.Home, "_");
        var moved = new List<string>();
        var placed = new List<string>();
        try {
            foreach (string d in new[] { zero, one, half }) if (Directory.Exists(d)) { Files.Move(d, Path.Combine(aside, Path.GetFileName(d))); moved.Add(d); }
            Files.Move(fresh, zero); placed.Add(zero);
            Files.Move(second, one); placed.Add(one);
        } catch (Exception e) {
            if (!(e is IOException) && !(e is UnauthorizedAccessException)) throw;
            foreach (string d in placed) Directory.Delete(d, true);            // only what this program has just put there
            foreach (string d in moved) Files.Move(Path.Combine(aside, Path.GetFileName(d)), d);
            throw new Trouble(Lang.T("The save could not be put in. The earlier one is unchanged. ({})", e.Message));
        }
    }
}

// One folder for each user, in it one for each game.
public class ByUser : Emulator {
    public override string[] Programs { get { return Known.ByUser; } }
    protected override string Temp { get { return Path.Combine(Root, "nand"); } }
    string Old { get { return Path.Combine(Root, "nand", "user", "save", "0000000000000000"); } }
    static string OldName(ulong a, ulong b) { return b.ToString("X16") + a.ToString("X16"); }
    static string NewName(ulong a, ulong b) { return string.Concat(BitConverter.GetBytes(a).Concat(BitConverter.GetBytes(b)).Select(x => x.ToString("x2"))); }
    public override List<EmuUser> Users() {
        var r = new List<EmuUser>();
        string p = Path.Combine(Root, "nand", "system", "save", "8000000000000010", "su", "avators", "profiles.dat");
        try {
            var b = File.Exists(p) ? File.ReadAllBytes(p) : new byte[0];
            for (int i = 0; i < 8 && 0x10 + (i + 1) * 0xC8 <= b.Length; i++) {
                int at = 0x10 + i * 0xC8, n = 0;
                var u = new EmuUser { A = BitConverter.ToUInt64(b, at), B = BitConverter.ToUInt64(b, at + 8) };
                if (u.A == 0 && u.B == 0) continue;
                while (n < 32 && b[at + 40 + n] != 0) n++;
                u.Name = Encoding.UTF8.GetString(b, at + 40, n);
                if (u.Name.Length == 0) u.Name = "User " + (r.Count + 1);
                r.Add(u);
            }
        } catch (IOException) { }
        // Folders of users that are not in the list (any more)
        if (Directory.Exists(Old)) foreach (string d in Directory.GetDirectories(Old)) {
            string n = Path.GetFileName(d);
            ulong a, b;
            if (n.Length != 32 || !Note.Hex(n.Substring(0, 16), out b) || !Note.Hex(n.Substring(16), out a) || (a == 0 && b == 0) || r.Any(u => u.A == a && u.B == b)) continue;
            r.Add(new EmuUser { A = a, B = b, Name = "User " + (r.Count + 1) });
        }
        return r;
    }
    string Folder(ulong app, EmuUser u) {
        // The newer place counts if it is there: the emulator does the same.
        string save = Path.Combine(Root, "nand", "user", "save"), id = app.ToString("X16");
        string next = u == null ? Path.Combine(save, "device", id, "0") : Path.Combine(save, "account", NewName(u.A, u.B), id, "0");
        return Directory.Exists(next) ? next : Path.Combine(Old, u == null ? OldName(0, 0) : OldName(u.A, u.B), id);
    }
    EmuSave Make(ulong app, EmuUser u) {
        var s = new EmuSave { App = app, Type = u == null ? 3 : 1, User = u, Folder = Folder(app, u) };
        Measure(s);
        return s;
    }
    public override List<EmuSave> Saves() {
        var r = new List<EmuSave>();
        string save = Path.Combine(Root, "nand", "user", "save");
        foreach (EmuUser u in new EmuUser[] { null }.Concat(Users())) {
            var apps = new HashSet<ulong>();
            foreach (string dir in new[] { Path.Combine(Old, u == null ? OldName(0, 0) : OldName(u.A, u.B)), u == null ? Path.Combine(save, "device") : Path.Combine(save, "account", NewName(u.A, u.B)) })
                if (Directory.Exists(dir)) foreach (string d in Directory.GetDirectories(dir)) { ulong app; if (Note.Hex(Path.GetFileName(d), out app) && app >> 56 == 1) apps.Add(app); }
            r.AddRange(apps.OrderBy(a => a).Select(a => Make(a, u)).Where(s => s.Files > 0));
        }
        return r;
    }
    public override List<EmuSave> Places(Note n) {
        if (n.Index != 0) throw new Trouble(Lang.T("This game keeps several saves for one user. {} can't take them apart.", Name));
        if (n.Type == 3) return new List<EmuSave> { Make(n.App, null) };
        var r = Users().Select(u => Make(n.App, u)).ToList();
        if (r.Count == 0) throw new Trouble(Lang.T("{1} has no user yet. Start any game in {1} once, close {1}, then try again.", Name));
        return r;
    }
    protected override void Swap(string fresh, EmuSave to, string aside) {
        string size = Path.Combine(to.Folder, Known.SizeFile);
        if (File.Exists(size)) File.Copy(size, Path.Combine(fresh, Known.SizeFile));
        bool there = Directory.Exists(to.Folder);
        try {
            if (there) Files.Move(to.Folder, aside); else Directory.CreateDirectory(Path.GetDirectoryName(to.Folder));
            Files.Move(fresh, to.Folder);
        } catch (Exception e) {
            if (!(e is IOException) && !(e is UnauthorizedAccessException)) throw;
            if (there && !Directory.Exists(to.Folder)) Files.Move(aside, to.Folder);
            throw new Trouble(Lang.T("The save could not be put in. The earlier one is unchanged. ({})", e.Message));
        }
    }
}

static class Files {
    // Virus scanners and Explorer like to hold on to a folder for a moment.
    public static void Move(string from, string to) {
        for (int i = 0; ; i++) {
            try { Directory.Move(from, to); return; } catch (IOException) { if (i == 10) throw; } catch (UnauthorizedAccessException) { if (i == 10) throw; }
            System.Threading.Thread.Sleep(150);
        }
    }
    public static void Copy(string from, string to) {
        Directory.CreateDirectory(to);
        foreach (string d in Directory.GetDirectories(from)) Copy(d, Path.Combine(to, Path.GetFileName(d)));
        foreach (string f in Directory.GetFiles(from)) File.Copy(f, Path.Combine(to, Path.GetFileName(f)));
    }
}

}
