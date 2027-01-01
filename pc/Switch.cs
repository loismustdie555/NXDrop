// NXDrop Saves for PC: the drive "Game Saves" of a connected Switch, by way of File Explorer's own parts.
// SPDX-License-Identifier: GPL-2.0-only
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text.RegularExpressions;
using System.Threading;
using System.Windows.Forms;

namespace NXDropPc {

public class SwitchSave {
    public string Name;                         // as File Explorer shows it; ".zip" is missing there if Windows hides it
    public ulong App;
    public string Game = "", User = "";
    public object Item;
    public static SwitchSave From(string name, object item) {
        var s = new SwitchSave { Name = name, Item = item };
        return Words.FromFileName(name, out s.App, out s.Game, out s.User) ? s : null;
    }
}

public abstract class Console {
    public abstract bool Look(out List<SwitchSave> saves);              // false: no Switch, or NXDrop is not open there
    protected abstract void Copy(object item, string folder);           // may still be going on afterwards
    public abstract void Send(string zip);

    // Copies a save to the PC and waits until all of it is there.
    public string Fetch(SwitchSave s, string folder) {
        string to = Path.Combine(folder, Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(to);
        Copy(s.Item, to);
        long last = -1;
        DateTime grown = DateTime.UtcNow;
        while ((DateTime.UtcNow - grown).TotalSeconds < 45) {
            Application.DoEvents();             // the copying runs on this thread's messages
            Thread.Sleep(100);
            string f = Directory.GetFiles(to).FirstOrDefault();
            if (f == null) continue;
            long n = new FileInfo(f).Length;
            if (n != last) { last = n; grown = DateTime.UtcNow; continue; }
            if (n == 0) continue;
            try { using (new FileStream(f, FileMode.Open, FileAccess.Read, FileShare.None)) { } SaveZip.Read(f); return f; } catch (IOException) { } catch (Trouble) { if ((DateTime.UtcNow - grown).TotalSeconds > 10) throw; }
        }
        throw new Trouble(Lang.T("The save didn't arrive from the Switch. Is the cable still connected and NXDrop still open?"));
    }
}

public class ExplorerConsole : Console {
    readonly HashSet<string> drives = Lang.Names("Game Saves");
    dynamic shell, folder;
    public override bool Look(out List<SwitchSave> saves) {
        saves = new List<SwitchSave>();
        folder = null;
        try {
            if (shell == null) shell = Activator.CreateInstance(Type.GetTypeFromProgID("Shell.Application"));
            string seen = "";
            foreach (dynamic device in shell.NameSpace(17).Items()) {   // 17: "This PC"
                if (device.IsFileSystem || !device.IsFolder) continue;
                int others = 0;
                foreach (dynamic drive in device.GetFolder.Items()) if (drives.Contains((string)drive.Name)) folder = drive.GetFolder; else others++;
                seen += ((string)device.Name).Contains("Nintendo") || folder != null ? " a Switch" : " another device";      // a phone may carry its owner's name
                seen += folder != null ? " with the drive Game Saves;" : " without the drive Game Saves, " + others + " others;";
                if (folder != null) break;
            }
            if (folder == null) { Log.Changed("File Explorer shows" + (seen.Length == 0 ? " no device" : seen)); return false; }
            foreach (dynamic i in folder.Items()) { var s = SwitchSave.From((string)i.Name, (object)i); if (s != null) saves.Add(s); }
            Log.Changed("File Explorer shows" + seen + " " + saves.Count + " saves");
            return true;
        } catch (Exception e) {                 // unplugged while looking
            Log.Changed("looking at the Switch: " + e);
            folder = null;
            return false;
        }
    }
    protected override void Copy(object item, string to) { shell.NameSpace(to).CopyHere(item, 4 | 16 | 1024); }
    public override void Send(string zip) {
        if (folder == null) throw new Trouble(Lang.T("Connect the Switch and open NXDrop there first."));
        Log.Line("to the Switch: " + new FileInfo(zip).Length + " bytes");
        folder.CopyHere(zip, 4 | 16 | 1024);
        for (int i = 0; i < 20; i++) { Application.DoEvents(); Thread.Sleep(100); }
    }
}

#if DEMO
// For tests and pictures without a Switch: a folder on the PC takes its place.
public class FolderConsole : Console {
    readonly string dir;
    public FolderConsole(string d) { dir = d; }
    public override bool Look(out List<SwitchSave> saves) {
        saves = Directory.Exists(dir) ? Directory.GetFiles(dir, "*.zip").OrderBy(f => f).Select(f => SwitchSave.From(Path.GetFileNameWithoutExtension(f), f)).Where(s => s != null).ToList() : null;
        return saves != null;
    }
    protected override void Copy(object item, string to) { File.Copy((string)item, Path.Combine(to, Path.GetFileName((string)item))); }
    public override void Send(string zip) { Directory.CreateDirectory(Path.Combine(dir, "sent")); File.Copy(zip, Path.Combine(dir, "sent", Path.GetFileName(zip)), true); }
}
#endif

}
