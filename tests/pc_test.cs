// Tests the PC helper's inside. Arguments: a folder that a real emulator has written, with the two invented saves, ZIP files made by NXDrop, a folder for work.
using System;
using System.Collections.Generic;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Text;
using NXDropPc;

static class Test {
    static int all, bad;
    static void Want(bool ok, string what) { all++; if (!ok) { bad++; System.Console.WriteLine("  WRONG: " + what); } }
    static string Fails(Action a, string what) { try { a(); } catch (Trouble e) { all++; System.Console.WriteLine("    " + what + ": \"" + e.Message + "\""); return e.Message; } Want(false, what); return ""; }
    static SortedDictionary<string, string> Tree(string d) {
        var r = new SortedDictionary<string, string>(StringComparer.Ordinal);
        if (!Directory.Exists(d)) return r;
        foreach (string x in Directory.GetDirectories(d, "*", SearchOption.AllDirectories)) r[x.Substring(d.Length)] = "folder";
        foreach (string x in Directory.GetFiles(d, "*", SearchOption.AllDirectories)) r[x.Substring(d.Length)] = Convert.ToBase64String(System.Security.Cryptography.SHA256.Create().ComputeHash(File.ReadAllBytes(x)));
        return r;
    }
    static bool Same(string a, string b) { var x = Tree(a); return x.Count > 0 && x.SequenceEqual(Tree(b)); }
    static void Zip(string p, string comment, params string[] names) {
        File.Delete(p);
        using (var z = new ZipArchive(File.Create(p), ZipArchiveMode.Create)) foreach (string n in names) { var e = z.CreateEntry(n); if (!n.EndsWith("/")) using (var o = e.Open()) o.Write(new byte[] { 1, 2, 3 }, 0, 3); }
        var c = Encoding.UTF8.GetBytes(comment);
        using (var f = new FileStream(p, FileMode.Open)) { f.Seek(-2, SeekOrigin.End); f.WriteByte((byte)c.Length); f.WriteByte((byte)(c.Length >> 8)); f.Write(c, 0, c.Length); }
    }
    static int Main(string[] a) {
        string ryu = a[0], zips = a[1], w = a[2], backups = Path.Combine(w, "backups");
        string zebra = Directory.GetFiles(zips, "*[[]0100ABCD00010000[]]*").Concat(Directory.GetFiles(zips)).First(f => f.Contains("0100ABCD00010000")), island = Directory.GetFiles(zips).First(f => f.Contains("0100ABCD00020000"));
        // languages: every file is packed in, nothing in them breaks a text
        foreach (var l in Lang.All) {
            Lang.Set(l[0]);
            Want(Lang.Code == l[0], "language " + l[0]);
            var d = Lang.Read(l[0]);
            Want(l[0] == "en" || d.Count > 500, "texts of " + l[0]);
            foreach (string k in d.Keys) { string t = Lang.N(k, 3, "A", "B", "C", "D"); Want(t.Length > 0 && !t.Contains("{") && !t.Contains("|"), l[0] + ": " + k); }
            Want(Lang.Names("Game Saves").Contains(Lang.T("Game Saves")) && Lang.T("No such text {}", 5) == "No such text 5", "names of the drive");
        }
        foreach (var x in new[] { "de-AT de", "pt-PT pt", "pt-BR pt-BR", "zh-TW zh-Hant", "zh-HK zh-Hant", "zh-CN zh-Hans", "zh-Hans-SG zh-Hans", "en-GB en", "sv-SE en", "xx en" }) Want(Lang.For(x.Split(' ')[0]) == x.Split(' ')[1], x);
        Lang.Set("en");
        // the log: five starts, nobody's name
        Want(Log.Clean("C:\\Users\\Anna B\\AppData\\Roaming\\Any, 3 saves") == "C:\\Users\\user\\AppData\\Roaming\\Any, 3 saves", "name in a path");
        Want(Log.Clean("Kart, 9, Anna [0100ABCD00010000].zip") == "Kart, 9, user [0100ABCD00010000].zip", "name in a save");
        string ld = Path.Combine(Path.GetTempPath(), "nxdrop-log-" + Guid.NewGuid().ToString("N"));
        for (int i = 1; i <= 7; i++) { Log.Open(ld); Log.Line("start " + i); Log.Changed("same"); Log.Changed("same"); }
        Want(Directory.GetFiles(Log.Folder).Length == 5 && File.ReadAllText(Path.Combine(Log.Folder, "log.txt")).Contains("start 7") && File.ReadAllText(Path.Combine(Log.Folder, "log-4.txt")).Contains("start 3"), "five logs");
        Want(File.ReadAllLines(Path.Combine(Log.Folder, "log-1.txt")).Length <= 2, "the same line only once");
        Directory.Delete(ld, true); Log.Folder = null;
        ulong app; string game, user;
        Want(Words.FromFileName(Path.GetFileName(zebra), out app, out game, out user) && app == 0x0100ABCD00010000 && user == "Jonas" && game.Contains("lda"), "file name");
        Want(Words.FromFileName(Path.GetFileNameWithoutExtension(zebra), out app, out game, out user), "file name without .zip");
        Want(Words.FileName("CON") == "Game" && Words.FileName(" a/b. ") == "a b" && Words.FileName("") == "Game", "names");
        var n = SaveZip.Read(zebra);
        Want(n.App == app && n.Type == 1 && n.User == "Jonas" && n.Game.StartsWith("Ze\u00e9lda") && n.Data > 0 && Note.Parse(n.Text()).Text() == n.Text(), "note");

        // two states of every save; folder made by an emulator itself
        var found = Emulator.Find(w, new[] { ryu });
        Want(found.Count == 1 && found[0] is TwoStates, "found");
        var e = found[0]; e.Running = () => new string[0];
        Want(Emulator.At(Path.Combine(ryu, "bis"), null) is TwoStates && Emulator.At(w, null) == null, "folders around it");
        var s = e.Saves();
        Want(s.Count == 2 && s.Count(x => x.Type == 3 && x.User == null) == 1 && s.Single(x => x.Type == 1).User.Name == "Player", "its saves");
        var to = e.Places(n);
        Want(to.Count == 1 && to[0].Data == 0x200000 && to[0].Journal == 0x100000, "place");
        string before = Path.Combine(w, "before"), plain = Path.Combine(w, "plain");
        CopyAll(to[0].Folder, before);
        e.Running = () => new[] { "explorer", Known.TwoStates[0] };
        Fails(() => e.Put(zebra, to[0], backups), "the emulator is open");
        Want(Same(before, to[0].Folder), "unchanged while open");
        e.Running = () => new[] { "explorer", "" };
        string kept = e.Put(zebra, to[0], backups);
        SaveZip.Unpack(zebra, plain);
        Want(Same(plain, to[0].Folder) && Same(plain, Path.Combine(to[0].Home, "1")), "put in");
        Want(Directory.GetDirectories(Path.Combine(ryu, "bis", "user"), "nxdrop*").Length == 0 && Directory.GetFileSystemEntries(to[0].Home).Length == 5, "nothing left behind");
        string back = Path.Combine(w, "back");
        SaveZip.Unpack(kept, back);
        Want(Same(before, back) && SaveZip.Read(kept).Before, "backup of the earlier one");
        System.Console.WriteLine("    backup: " + kept.Substring(w.Length));
        e.Put(kept, to[0], backups);
        Want(Same(before, to[0].Folder), "and back again");
        e.Put(zebra, to[0], backups);
        Want(e.Put(island, e.Places(SaveZip.Read(island))[0], backups) != null, "the one for all users");
        foreach (var x in e.Saves()) { x.Game = x.Type == 1 ? "Ze\u00e9lda" : "Island"; System.Console.WriteLine("    for the Switch: " + Path.GetFileName(e.Get(x, Path.Combine(w, "out")))); }
        Fails(() => e.Places(new Note { App = 0x0100000000099000, Game = "Other" }), "no save there yet");
        // a disk that says no in the middle
        var gone = e.Places(n)[0];
        CopyAll(gone.Folder, Path.Combine(w, "now"));
        gone.Home = Path.Combine(w, "not there"); 
        Fails(() => e.Put(zebra, gone, backups), "a fault while putting it in");
        Want(Same(Path.Combine(w, "now"), gone.Folder), "unchanged after a fault");

        // one folder for each user
        string yz = Path.Combine(w, Known.Folders[2]), prof = Path.Combine(yz, "nand", "system", "save", "8000000000000010", "su", "avators");
        Directory.CreateDirectory(prof);
        Want(Emulator.Find(w, new string[0]).Single().Name.Equals(Known.Folders[2], StringComparison.OrdinalIgnoreCase), "found by its name");
        var y = Emulator.Find(w, new string[0]).Single(); y.Running = () => new string[0];
        Fails(() => y.Places(n), "no user yet");
        var p = new byte[0x650];
        BitConverter.GetBytes(0x1122334455667788UL).CopyTo(p, 0x10); BitConverter.GetBytes(0x99AABBCCDDEEFF00UL).CopyTo(p, 0x18); Encoding.UTF8.GetBytes("Anna").CopyTo(p, 0x10 + 40);
        BitConverter.GetBytes(7UL).CopyTo(p, 0x10 + 0xC8); Encoding.UTF8.GetBytes("Ben").CopyTo(p, 0x10 + 0xC8 + 40);
        File.WriteAllBytes(Path.Combine(prof, "profiles.dat"), p);
        var pl = y.Places(n);
        Want(pl.Count == 2 && pl[0].User.Name == "Anna" && pl[1].User.Name == "Ben" && pl[0].Folder.EndsWith(Path.Combine("0000000000000000", "99AABBCCDDEEFF001122334455667788", "0100ABCD00010000")), "its users");
        Want(y.Put(zebra, pl[0], backups) == null && Same(plain, pl[0].Folder), "a new save");
        File.WriteAllBytes(Path.Combine(pl[0].Folder, Known.SizeFile), new byte[16]);
        File.WriteAllText(Path.Combine(pl[0].Folder, "extra.txt"), "x");
        Want(y.Put(zebra, pl[0], backups) != null && File.Exists(Path.Combine(pl[0].Folder, Known.SizeFile)) && !File.Exists(Path.Combine(pl[0].Folder, "extra.txt")), "over an existing one");
        var ys = y.Saves();
        Want(ys.Count == 1 && ys[0].User.Name == "Anna" && ys[0].Files == Directory.GetFiles(plain, "*", SearchOption.AllDirectories).Length, "saves of its users");
        string got = y.Get(ys[0], Path.Combine(w, "out2")), un = Path.Combine(w, "un");
        SaveZip.Unpack(got, un);
        Want(Same(plain, un), "taken out");
        string next = Path.Combine(yz, "nand", "user", "save", "account", "8877665544332211" + "00ffeeddccbbaa99", "0100ABCD00010000", "0");
        Directory.CreateDirectory(next);
        Want(y.Places(n)[0].Folder == next, "the newer place");
        Want(y.Places(SaveZip.Read(island)).Single().Folder.EndsWith(Path.Combine(new string('0', 32), "0100ABCD00020000")), "for all users");
        Directory.CreateDirectory(Path.Combine(w, "portable-one", "user", "nand", "user", "save"));
        Want(Emulator.At(Path.Combine(w, "portable-one"), null) is ByUser, "portable");
        // every folder the window knows by name, and a program that is open beside it
        string many = Path.Combine(w, "many");
        foreach (string x in Known.Folders) Directory.CreateDirectory(Path.Combine(many, x, Known.TwoStates.Any(t => x.StartsWith(t)) ? "bis" : "nand", "user", "save"));
        var every = Emulator.Find(many, new string[0]);
        Want(every.Count == Known.Folders.Length && every.Count(x => x is TwoStates) == 2, "all folders found");
        foreach (var x in every) { var it = x; it.Running = () => new[] { Path.GetFileName(it.Root) }; bool open = false; try { it.MustBeClosed(); } catch (Trouble) { open = true; } Want(open, "sees that it is open: " + it.Name); }
        Directory.CreateDirectory(Path.Combine(w, "portable-two", "portable", "bis", "user", "save"));
        Want(Emulator.At(Path.Combine(w, "portable-two"), null).Name == "Emulator" && Emulator.At(Path.Combine(w, "portable-two"), null) is TwoStates, "portable, two states");

        // on purpose
        string z = Path.Combine(w, "z.zip"), note = n.Text();
        var place = y.Places(n)[1];
        foreach (var x in new[] { new[] { "../up.txt" }, new[] { "a/../../up.txt" }, new[] { "/abs" }, new[] { "C:/x" }, new[] { "a\\b" }, new[] { "a", "A" }, new[] { "a", "a/b" }, new[] { "dot." }, new[] { "only/" }, new string[0] }) {
            Zip(z, note, x);
            if (x.Length == 2 && x[1] == "a/b") { bool threw = false; try { y.Put(z, place, backups); } catch (Exception) { threw = true; } Want(threw, "file and folder"); }
            else Fails(() => y.Put(z, place, backups), string.Join(" + ", x));
            Want(!Directory.Exists(place.Folder) && !File.Exists(Path.Combine(w, "up.txt")), "nothing written");
        }
        Zip(z, "", "a"); Fails(() => SaveZip.Read(z), "without a note");
        Zip(z, note.Replace("app=01", "app=05"), "a"); Fails(() => SaveZip.Read(z), "not a game");
        File.WriteAllBytes(z, new byte[0]); Fails(() => SaveZip.Read(z), "empty file");
        var good = File.ReadAllBytes(zebra);
        var r = new Random(5);
        int refused = 0;
        for (int i = 0; i < 300; i++) {
            var b = (byte[])good.Clone();
            if (i % 3 == 0) Array.Resize(ref b, r.Next(b.Length)); else for (int k = 0; k < 1 + i % 4; k++) b[r.Next(b.Length)] ^= (byte)(1 + r.Next(255));
            File.WriteAllBytes(z, b);
            string d = Path.Combine(w, "fz");
            if (Directory.Exists(d)) Directory.Delete(d, true);
            try { SaveZip.Read(z); SaveZip.Unpack(z, d); Want(Same(plain, d), "damaged and not noticed, " + i); } catch (Trouble) { refused++; } catch (Exception x) { Want(false, "damaged: " + x.GetType() + " " + x.Message); }
        }
        Want(refused > 200, "damaged files refused: " + refused);
        System.Console.WriteLine("pc: " + all + " checks, " + bad + " wrong");
        return bad == 0 ? 0 : 1;
    }
    static void CopyAll(string a, string b) { Directory.CreateDirectory(b); foreach (string d in Directory.GetDirectories(a)) CopyAll(d, Path.Combine(b, Path.GetFileName(d))); foreach (string f in Directory.GetFiles(a)) File.Copy(f, Path.Combine(b, Path.GetFileName(f))); }
}
