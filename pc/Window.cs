// NXDrop Saves for PC: the window. Left the Switch, right an emulator, between them two arrows.
// SPDX-License-Identifier: GPL-2.0-only
using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Threading;
using System.Windows.Forms;

namespace NXDropPc {

static class Look {
    public static readonly Color Back = Color.FromArgb(235, 235, 235), Card = Color.White, Ink = Color.FromArgb(45, 45, 45), Soft = Color.FromArgb(110, 110, 110),
        Blue = Color.FromArgb(50, 80, 240), Line = Color.FromArgb(205, 205, 205), Bad = Color.FromArgb(200, 40, 30);
    public static Font Of(float size, FontStyle s = FontStyle.Regular) { return new Font("Segoe UI", size, s); }
    public static Button Button(string text, bool main, EventHandler click) {
        var b = new Button { Text = text, FlatStyle = FlatStyle.Flat, Font = Of(10, main ? FontStyle.Bold : FontStyle.Regular), AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink, Padding = new Padding(10, 6, 10, 6),
            BackColor = main ? Blue : Card, ForeColor = main ? Color.White : Ink, Margin = new Padding(4), Anchor = AnchorStyles.Left | AnchorStyles.Right, UseMnemonic = false };
        b.FlatAppearance.BorderColor = main ? Blue : Line;
        b.EnabledChanged += (s, e) => { b.BackColor = b.Enabled && main ? Blue : b.Enabled ? Card : Back; b.FlatAppearance.BorderColor = b.Enabled && main ? Blue : Line; };
        b.Click += click;
        return b;
    }
}

// A question with a list: which user, for example.
class Choice : Form {
    readonly ListBox list = new ListBox { Dock = DockStyle.Fill, Font = Look.Of(11), IntegralHeight = false, BorderStyle = BorderStyle.FixedSingle };
    readonly CheckBox all = new CheckBox { Text = Lang.T("Do the same for all others"), AutoSize = true, Checked = true, Font = Look.Of(10) };
    public Choice(string question, IEnumerable<string> options, bool more) {
        Text = "NXDrop Saves"; Font = Look.Of(10); BackColor = Look.Back; ClientSize = new Size(460, 300); StartPosition = FormStartPosition.CenterParent;
        FormBorderStyle = FormBorderStyle.FixedDialog; MinimizeBox = MaximizeBox = false; Padding = new Padding(16); ShowInTaskbar = false;
        foreach (string o in options) list.Items.Add(o);
        list.SelectedIndex = 0;
        var row = new FlowLayoutPanel { Dock = DockStyle.Bottom, FlowDirection = FlowDirection.RightToLeft, AutoSize = true };
        var ok = Look.Button(Lang.T("Continue"), true, null); ok.DialogResult = DialogResult.OK;
        var no = Look.Button(Lang.T("Cancel"), false, null); no.DialogResult = DialogResult.Cancel;
        row.Controls.Add(ok); row.Controls.Add(no);
        if (more) row.Controls.Add(all);
        list.DoubleClick += (s, e) => { DialogResult = DialogResult.OK; };
        Controls.Add(list);
        Controls.Add(new Label { Text = question, Dock = DockStyle.Top, Font = Look.Of(12, FontStyle.Bold), ForeColor = Look.Ink, Height = 60 });
        Controls.Add(row);
        AcceptButton = ok; CancelButton = no;
    }
    public int Picked { get { return list.SelectedIndex; } }
    public bool ForAll { get { return all.Checked; } }
}

// How to report a fault: three steps, one folder.
class Help : Form {
    public Help() {
        Text = "NXDrop Saves"; Font = Look.Of(10); BackColor = Look.Back; AutoSize = true; AutoSizeMode = AutoSizeMode.GrowAndShrink; StartPosition = FormStartPosition.CenterParent;
        FormBorderStyle = FormBorderStyle.FixedDialog; MinimizeBox = MaximizeBox = false; ShowInTaskbar = false;
        var t = new TableLayoutPanel { ColumnCount = 1, AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink, Padding = new Padding(20, 16, 20, 12) };
        Action<string, Font, Color, int> add = (s, f, c, below) => t.Controls.Add(new Label { Text = s, Font = f, ForeColor = c, AutoSize = true, MaximumSize = new Size(560, 0), Margin = new Padding(0, 0, 0, below), UseMnemonic = false });
        add(Lang.T("Something went wrong?"), Look.Of(14, FontStyle.Bold), Look.Ink, 12);
        add(Lang.T("1. Click \"{}\" and \"{}\".\n2. Drag the files from the folder into the report.\n3. Say what you did just before it happened.", Lang.T("Open the Folder"), Lang.T("Open the Web Page")), Look.Of(11), Look.Ink, 12);
        add(Lang.T("I do not condone or support piracy in any form. I will not help with any errors or issues that occur due to piracy."), Look.Of(10, FontStyle.Bold), Look.Ink, 12);
        add(Lang.T("The files hold only notes about this program: no saves and no names of users. A report needs a free GitHub account. Nothing is ever sent by itself."), Look.Of(9), Look.Soft, 14);
        var row = new FlowLayoutPanel { AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink, MaximumSize = new Size(580, 0), Margin = new Padding(0) };
        row.Controls.Add(Look.Button(Lang.T("Open the Folder"), true, (s, e) => Go(Log.Folder)));
        row.Controls.Add(Look.Button(Lang.T("Open the Web Page"), true, (s, e) => Go(Log.Page)));
        var ok = Look.Button(Lang.T("OK"), false, null); ok.DialogResult = DialogResult.OK;
        row.Controls.Add(ok);
        t.Controls.Add(row);
        Controls.Add(t);
        AcceptButton = CancelButton = ok;
    }
    void Go(string what) {
        if (what == null) return;
        try { Process.Start(new ProcessStartInfo { FileName = what, UseShellExecute = true }); } catch (Exception) { MessageBox.Show(this, what, "NXDrop Saves"); }
    }
}

public class MainWindow : Form {
    readonly ListView left = List(), right = List();
    readonly ComboBox which = new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList, Font = Look.Of(11), Dock = DockStyle.Fill, Margin = new Padding(0, 0, 6, 0) };
    readonly Label hintLeft = Hint(), hintRight = Hint(), status = new Label { Dock = DockStyle.Fill, AutoSize = false, TextAlign = ContentAlignment.MiddleLeft, Font = Look.Of(10), ForeColor = Look.Soft, UseMnemonic = false };
    readonly Button toPc, toSwitch, fromFile, toFile;
    readonly CheckBox allLeft = All(), allRight = All();
    readonly Console console;
    readonly BlockingCollection<Action> work = new BlockingCollection<Action>();
    readonly string home, data, temp;
    readonly Dictionary<ulong, string> names = new Dictionary<ulong, string>();
    readonly List<string> further = new List<string>();
    List<SwitchSave> onSwitch;
    List<EmuSave> inEmulator = new List<EmuSave>();
    string shownLeft = null;
    bool busy, filling;
    volatile bool closing;

    static ListView List() {
        var l = new ListView { View = View.Details, CheckBoxes = true, FullRowSelect = true, BorderStyle = BorderStyle.None, Dock = DockStyle.Fill, Font = Look.Of(10), HeaderStyle = ColumnHeaderStyle.Nonclickable, ShowItemToolTips = true, BackColor = Look.Card, ForeColor = Look.Ink };
        l.Columns.Add(Lang.T("Game"), 250); l.Columns.Add(Lang.T("User"), Math.Max(110, 22 + Math.Max(TextRenderer.MeasureText(Lang.T("All users"), l.Font).Width, TextRenderer.MeasureText(Lang.T("User"), l.Font).Width)));
        l.Resize += (s, e) => Fit(l);
        return l;
    }
    static void Fit(ListView l) { int w = l.ClientSize.Width - 4, rest = 0; for (int i = 1; i < l.Columns.Count; i++) rest += l.Columns[i].Width; if (w - rest > 100) l.Columns[0].Width = w - rest; }
    static Label Hint() { return new Label { Dock = DockStyle.Fill, TextAlign = ContentAlignment.MiddleCenter, Font = Look.Of(11), ForeColor = Look.Soft, BackColor = Look.Card, UseMnemonic = false, Padding = new Padding(16) }; }
    static CheckBox All() { return new CheckBox { Text = Lang.T("Select All"), AutoSize = true, Font = Look.Of(10), ForeColor = Look.Ink, Margin = new Padding(4, 6, 0, 6) }; }

    public MainWindow(Console c, string documents, string appData) {
        console = c;
        data = appData;
        wanted = Wanted(appData);
        home = Path.Combine(documents, "NXDrop");
        temp = Path.Combine(Path.GetTempPath(), "NXDrop Saves", Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(temp);
        Recall(names, further);

        SuspendLayout();
        AutoScaleDimensions = new SizeF(96, 96);
        AutoScaleMode = AutoScaleMode.Dpi;
        Text = "NXDrop Saves " + Program.Version; BackColor = Look.Back; Font = Look.Of(10); ClientSize = new Size(1020, 620); MinimumSize = new Size(860, 480); StartPosition = FormStartPosition.CenterScreen; AllowDrop = true;
        try { Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath); } catch (Exception) { }

        toPc = Look.Button(Lang.T("Copy to\nEmulator") + "  \u2192", true, (s, e) => ToEmulator());
        toSwitch = Look.Button("\u2190  " + Lang.T("Copy to\nSwitch"), true, (s, e) => ToSwitch());
        fromFile = Look.Button(Lang.T("Open a Save File..."), false, (s, e) => OpenFile());
        toFile = Look.Button(Lang.T("Save as a File..."), false, (s, e) => SaveFile());
        var add = Look.Button(Lang.T("Add..."), false, (s, e) => AddFolder());
        add.Padding = new Padding(4, 1, 4, 1); add.Margin = new Padding(0); add.Anchor = AnchorStyles.Top | AnchorStyles.Right;

        var all = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 3, RowCount = 3, Padding = new Padding(16, 12, 16, 12) };
        all.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 50)); all.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 150)); all.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 50));
        all.RowStyles.Add(new RowStyle(SizeType.Percent, 100)); all.RowStyles.Add(new RowStyle(SizeType.AutoSize)); all.RowStyles.Add(new RowStyle(SizeType.Absolute, 44));
        all.Controls.Add(Card(Lang.T("On the Switch"), null, null, left, hintLeft, allLeft), 0, 0);
        all.Controls.Add(Card(Lang.T("On This PC"), which, add, right, hintRight, allRight), 2, 0);
        var mid = new TableLayoutPanel { Dock = DockStyle.Fill, RowCount = 4, ColumnCount = 1, Margin = new Padding(6, 0, 6, 0) };
        mid.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        mid.RowStyles.Add(new RowStyle(SizeType.Percent, 50)); mid.RowStyles.Add(new RowStyle(SizeType.Absolute, 74)); mid.RowStyles.Add(new RowStyle(SizeType.Absolute, 74)); mid.RowStyles.Add(new RowStyle(SizeType.Percent, 50));
        foreach (var b in new[] { toPc, toSwitch }) { b.AutoSize = false; b.Dock = DockStyle.Fill; b.Padding = new Padding(0); }
        mid.Controls.Add(toPc, 0, 1); mid.Controls.Add(toSwitch, 0, 2);
        all.Controls.Add(mid, 1, 0);
        var row = new FlowLayoutPanel { Dock = DockStyle.Fill, AutoSize = true, Margin = new Padding(0, 8, 0, 0) };
        row.Controls.Add(fromFile); row.Controls.Add(toFile); row.Controls.Add(Look.Button(Lang.T("Show Backups"), false, (s, e) => ShowBackups())); row.Controls.Add(Tongue()); row.Controls.Add(Look.Button(Lang.T("Something went wrong?"), false, (s, e) => { using (var h = new Help()) h.ShowDialog(this); }));
        all.Controls.Add(row, 0, 1); all.SetColumnSpan(row, 3);
        all.Controls.Add(status, 0, 2); all.SetColumnSpan(status, 3);
        Controls.Add(all);
        ResumeLayout(true);

        foreach (var p in new[] { new { l = left, a = allLeft }, new { l = right, a = allRight } }) {
            var x = p;
            x.l.ItemChecked += (s, e) => { if (filling) return; filling = true; x.a.Checked = x.l.Items.Count > 0 && x.l.CheckedItems.Count == x.l.Items.Count; filling = false; Buttons(); };
            x.l.ItemActivate += (s, e) => { foreach (ListViewItem i in x.l.SelectedItems) i.Checked = !i.Checked; };
            x.a.CheckedChanged += (s, e) => { if (filling) return; filling = true; foreach (ListViewItem i in x.l.Items) i.Checked = x.a.Checked; filling = false; Buttons(); };
        }
        which.SelectedIndexChanged += (s, e) => { if (!filling) { FillRight(); } };
        DragEnter += (s, e) => { if (!busy && Zips(e.Data).Length > 0) e.Effect = DragDropEffects.Copy; };
        DragDrop += (s, e) => { var f = Zips(e.Data); BeginInvoke((Action)(() => PutIn(f.ToList(), null))); };

        FindEmulators(null);
        Buttons();
        Say(Lang.T("Close the emulator before you copy. Your earlier save is backed up first, every time."), false);
        var t = new Thread(Run) { IsBackground = true, Name = "work" };
        t.SetApartmentState(ApartmentState.STA);    // File Explorer's parts want that
        t.Start();
        var tick = new System.Windows.Forms.Timer { Interval = 2500 };
        tick.Tick += (s, e) => { tick.Interval = onSwitch == null ? 2500 : 10000; if (!busy && work.Count == 0) work.Add(LookAtSwitch); };
        Shown += (s, e) => { work.Add(LookAtSwitch); tick.Start(); };
        FormClosing += (s, e) => {
            if (busy) { e.Cancel = true; Say(Lang.T("One moment: this copy is still being finished."), false); return; }
            closing = true; work.CompleteAdding();
            try { Directory.Delete(temp, true); } catch (Exception) { }
        };
    }
    static string[] Zips(IDataObject d) { var f = d.GetDataPresent(DataFormats.FileDrop) ? d.GetData(DataFormats.FileDrop) as string[] : null; return f == null ? new string[0] : f.Where(x => x.EndsWith(".zip", StringComparison.OrdinalIgnoreCase)).ToArray(); }

    static Control Card(string title, Control pick, Control more, ListView list, Label hint, CheckBox all) {
        var t = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 1, RowCount = 4, BackColor = Look.Card, Padding = new Padding(14, 10, 14, 8), Margin = new Padding(0) };
        t.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        t.RowStyles.Add(new RowStyle(SizeType.Absolute, 36)); t.RowStyles.Add(new RowStyle(SizeType.Absolute, 38)); t.RowStyles.Add(new RowStyle(SizeType.Percent, 100)); t.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        t.Controls.Add(new Label { Text = title, Font = Look.Of(14, FontStyle.Bold), ForeColor = Look.Ink, Dock = DockStyle.Fill }, 0, 0);
        if (pick != null) {
            var p = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 2, RowCount = 1, Margin = new Padding(0) };
            p.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100)); p.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
            p.Controls.Add(pick, 0, 0); p.Controls.Add(more, 1, 0);
            t.Controls.Add(p, 0, 1);
        } else t.Controls.Add(new Label { Text = Lang.T("Saves of NXDrop's drive \"{}\"", Lang.T("Game Saves")), Font = Look.Of(10), ForeColor = Look.Soft, Dock = DockStyle.Fill }, 0, 1);
        var both = new Panel { Dock = DockStyle.Fill, Margin = new Padding(0) };
        both.Controls.Add(hint); both.Controls.Add(list);
        t.Controls.Add(both, 0, 2);
        t.Controls.Add(all, 0, 3);
        return t;
    }

    // ---- work apart from the window ----
    void Run() { foreach (var a in work.GetConsumingEnumerable()) { try { a(); } catch (Exception e) { Log.Fault("in the background", e); } } }
    void Ui(Action a) { if (closing) return; try { Invoke(a); } catch (ObjectDisposedException) { } catch (InvalidOperationException) { } }
    // done gets the sentence for the bottom line
    void Do(string doing, Func<string> job, Action after = null) {
        busy = true; Buttons(); Say(doing, false); Cursor = Cursors.WaitCursor;
        work.Add(() => {
            string said, bad = null, name = job.Method.Name.Split('<', '>').ElementAtOrDefault(1);       // ToSwitch, PutIn...
            Log.Line("begins: " + name);
            try { said = job(); Log.Line("done: " + name); }
            catch (Trouble e) { Log.Fault(name, e); said = null; bad = e.Message; }
            catch (Exception e) { Log.Fault(name, e); said = null; bad = Lang.T("That didn't work") + ": " + e.Message; }
            Ui(() => { busy = false; Cursor = Cursors.Default; FindEmulators(Current); Buttons(); if (bad == null) { Say(said, false); if (after != null) after(); } else { Say(bad, true); MessageBox.Show(this, bad, "NXDrop Saves", MessageBoxButtons.OK, MessageBoxIcon.Warning); } });
        });
    }
    void Say(string s, bool bad) { status.Text = s; status.ForeColor = bad ? Look.Bad : Look.Soft; }
    void Buttons() {
        toPc.Enabled = !busy && Current != null && left.CheckedItems.Count > 0;
        toSwitch.Enabled = !busy && onSwitch != null && right.CheckedItems.Count > 0;
        fromFile.Enabled = !busy && Current != null;
        toFile.Enabled = !busy && right.CheckedItems.Count > 0;
        which.Enabled = !busy && which.Items.Count > 0;
        left.Enabled = right.Enabled = allLeft.Enabled = allRight.Enabled = !busy;
    }

    // ---- lists ----
    void LookAtSwitch() {
        List<SwitchSave> found;
        bool there = console.Look(out found);
        Ui(() => {
            onSwitch = there ? found : null;
            bool learnt = false;
            if (there) foreach (var s in found) if (!names.ContainsKey(s.App) || names[s.App] != s.Game) { names[s.App] = s.Game; learnt = true; }
            if (learnt) { Store(); FillRight(); }
            string now = there ? string.Join("\n", found.Select(s => s.Name)) : null;
            hintLeft.Text = there ? Lang.T("No saves on this console yet") : "1.  " + Lang.T("Open NXDrop on the Switch") + "\n2.  " + Lang.T("Connect the Switch and this PC with the USB cable") + "\n\n" + Lang.T("The saves appear here by themselves.");
            hintLeft.Visible = !there || found.Count == 0;
            if (now != shownLeft) {
                shownLeft = now;
                var had = new HashSet<string>(left.CheckedItems.Cast<ListViewItem>().Select(i => ((SwitchSave)i.Tag).Name));
                filling = true;
                left.BeginUpdate(); left.Items.Clear();
                if (there) foreach (var s in found) left.Items.Add(new ListViewItem(new[] { s.Game, s.User == "All users" || s.User == "Unknown user" ? Lang.T(s.User) : s.User }) { Tag = s, Checked = had.Contains(s.Name) });
                left.EndUpdate(); Fit(left);
                allLeft.Checked = left.Items.Count > 0 && left.CheckedItems.Count == left.Items.Count;
                filling = false;
            }
            Buttons();
        });
    }
    class Entry { public Emulator E; public override string ToString() { return E.Name; } }
    Emulator Current { get { var e = which.SelectedItem as Entry; return e == null ? null : e.E; } }
    void FindEmulators(Emulator keep) {
        filling = true;
        which.Items.Clear();
        foreach (var e in Emulator.Find(data, further)) which.Items.Add(new Entry { E = e });
        if (which.Items.Count > 0) which.SelectedIndex = 0;
        if (keep != null) for (int i = 0; i < which.Items.Count; i++) if (((Entry)which.Items[i]).E.Root == keep.Root) which.SelectedIndex = i;
        filling = false;
        FillRight();
    }
    void FillRight() {
        var e = Current;
        string bad = null;
        try { inEmulator = e == null ? new List<EmuSave>() : e.Saves(); } catch (Exception x) { inEmulator = new List<EmuSave>(); bad = x.Message; Log.Fault("reading the saves of an emulator", x); }
        Log.Line("on this PC: " + (e == null ? "no emulator" : e.Name + " in " + e.Root + ", " + inEmulator.Count + " saves, " + inEmulator.Count(s => s.Game.Length == 0) + " without a name"));
        foreach (var s in inEmulator) if (s.Game.Length == 0) s.Game = names.ContainsKey(s.App) ? names[s.App] : "";
        filling = true;
        right.BeginUpdate(); right.Items.Clear();
        foreach (var s in inEmulator.OrderBy(s => s.Game.Length == 0).ThenBy(s => s.Game, StringComparer.CurrentCultureIgnoreCase))
            right.Items.Add(new ListViewItem(new[] { s.Game.Length > 0 ? s.Game : Lang.T("Game {}", s.App.ToString("X16")), s.User == null ? Lang.T("All users") : s.User.Name == "Unknown user" ? Lang.T(s.User.Name) : s.User.Name }) { Tag = s, ToolTipText = Words.Size(s.Bytes) + ", " + Words.When(s.Changed) });
        right.EndUpdate(); Fit(right);
        allRight.Checked = false;
        filling = false;
        hintRight.Text = bad ?? (e == null ? Lang.T("No emulator found. Click \"{}\" and choose its folder.", Lang.T("Add...")) : Lang.T("No saves in {} yet.", e.Name));
        hintRight.Visible = inEmulator.Count == 0;
        Buttons();
    }

    // ---- what the buttons do ----
    static List<T> Checked<T>(ListView l) { return l.CheckedItems.Cast<ListViewItem>().Select(i => (T)i.Tag).ToList(); }
    static string Count(int n) { return Lang.N("{} save|{} saves", n); }

    void ToEmulator() {
        var what = Checked<SwitchSave>(left);
        var files = new List<string>();
        Do(Lang.T("Copying...") + " " + Count(what.Count), () => {
            foreach (var s in what) { Ui(() => Say(Lang.T("Copying...") + " " + s.Game, false)); files.Add(console.Fetch(s, temp)); Log.Line("from the Switch: [" + s.App.ToString("X16") + "], " + new FileInfo(files.Last()).Length + " bytes"); }
            return Lang.T("Copied from the Switch.");
        }, () => PutIn(files, temp));
    }
    // Which save goes where is asked first; then all of them are put in.
    void PutIn(List<string> files, string own) {
        var e = Current;
        if (e == null || files.Count == 0 || busy) return;
        var jobs = new List<KeyValuePair<string, EmuSave>>();
        var bad = new List<string>();
        EmuUser always = null;
        foreach (string f in files) {
            try {
                var n = SaveZip.Read(f);
                if (n.Game.Length > 0 && !names.ContainsKey(n.App)) names[n.App] = n.Game;
                var p = e.Places(n);
                EmuSave to = p.Count == 1 ? p[0] : p.FirstOrDefault(x => always != null && x.User != null && x.User.A == always.A && x.User.B == always.B);
                if (to == null) {
                    using (var c = new Choice((n.Game.Length > 0 ? n.Game + "\n" : "") + Lang.T("Whose save in {} shall be replaced?", e.Name), p.Select(x => x.User.Name + (x.Files == 0 ? "  (" + Lang.T("no save yet") + ")" : "")), files.Count > 1)) {
                        if (c.ShowDialog(this) != DialogResult.OK) { Say(Lang.T("Nothing was changed."), false); return; }
                        to = p[c.Picked];
                        if (c.ForAll) always = to.User;
                    }
                }
                if (to.Game.Length == 0) to.Game = n.Game;
                jobs.Add(new KeyValuePair<string, EmuSave>(f, to));
            } catch (Trouble x) { Log.Fault("choosing a place", x); bad.Add((files.Count > 1 ? Path.GetFileNameWithoutExtension(f) + ":\n" : "") + x.Message); }
            catch (IOException x) { Log.Fault("choosing a place", x); bad.Add(x.Message); }
        }
        Store();
        if (jobs.Count > 0) {
            string text = (jobs.Count == 1 && jobs[0].Value.Game.Length > 0 ? Lang.T("Put \"{}\" into {}?", jobs[0].Value.Game, e.Name) : Lang.N("Put {} save into {}?|Put {} saves into {}?", jobs.Count, e.Name)) + "\n\n" + Lang.T("What is there now will be replaced. A backup is made first.");
            if (bad.Count > 0) text += "\n\n" + Lang.T("Left out:") + "\n" + string.Join("\n", bad);
            if (MessageBox.Show(this, text, "NXDrop Saves", MessageBoxButtons.OKCancel, MessageBoxIcon.Question) != DialogResult.OK) { Say(Lang.T("Nothing was changed."), false); return; }
        } else { string all = string.Join("\n\n", bad); Say(bad[0].Replace('\n', ' '), true); MessageBox.Show(this, all, "NXDrop Saves", MessageBoxButtons.OK, MessageBoxIcon.Warning); return; }
        Do(Lang.T("Copying...") + " " + Count(jobs.Count), () => {
            int done = 0, kept = 0;
            foreach (var j in jobs) {
                try { if (e.Put(j.Key, j.Value, Path.Combine(home, "Emulator Save Backups")) != null) kept++; done++; Log.Line("into " + e.Name + ": [" + j.Value.App.ToString("X16") + "], backups so far " + kept); }
                catch (Trouble x) { Log.Fault("putting in", x); if (done == 0) throw; throw new Trouble(Lang.T("{} of {}", done, jobs.Count) + ". " + x.Message); }
                finally { if (own != null) try { File.Delete(j.Key); } catch (IOException) { } }
            }
            return Lang.N("{} save is in {} now.|{} saves are in {} now.", done, e.Name) + (kept > 0 ? " " + Lang.T("What was there before is under \"{}\".", Lang.T("Show Backups")) : "");
        });
    }
    void ToSwitch() {
        var what = Checked<EmuSave>(right); var e = Current;
        Do(Lang.T("Copying...") + " " + Count(what.Count), () => {
            foreach (var s in what) console.Send(e.Get(s, Path.Combine(temp, "to Switch")));
            return Lang.T("Now look at the Switch: NXDrop asks there who gets the save.");
        });
    }
    void OpenFile() {
        using (var d = new OpenFileDialog { Filter = Lang.T("Saves from NXDrop") + " (*.zip)|*.zip", Multiselect = true, Title = Lang.T("Open a Save File...") }) if (d.ShowDialog(this) == DialogResult.OK) PutIn(d.FileNames.ToList(), null);
    }
    void SaveFile() {
        var what = Checked<EmuSave>(right); var e = Current;
        string dir = Path.Combine(home, "Saves from " + Words.FileName(e.Name));
        Do(Lang.T("Copying...") + " " + Count(what.Count), () => {
            foreach (var s in what) e.Get(s, dir);
            Ui(() => OpenFolder(dir));
            return Lang.N("{} save stored as a ZIP file.|{} saves stored as ZIP files.", what.Count) + " " + Lang.T("To take one to the Switch, drop it onto the drive \"{}\".", Lang.T("Game Saves"));
        });
    }
    void ShowBackups() { string d = Path.Combine(home, "Emulator Save Backups"); if (Directory.Exists(d)) OpenFolder(d); else Say(Lang.T("There are no backups yet. One is made each time before a save in the emulator is replaced."), false); }
    void OpenFolder(string dir) { try { Process.Start(new ProcessStartInfo { FileName = dir, UseShellExecute = true }); } catch (Exception) { Say(dir, false); } }
    void AddFolder() {
        using (var d = new FolderBrowserDialog { Description = Lang.T("Choose the emulator's data folder. In the emulator: File, Open Emulator Folder.") }) {
            if (d.ShowDialog(this) != DialogResult.OK) return;
            var e = Emulator.At(d.SelectedPath, null);
            if (e == null) { Log.Line("no emulator in " + d.SelectedPath); MessageBox.Show(this, Lang.T("There are no emulator saves in this folder.") + "\n\n" + Lang.T("Choose the emulator's data folder. In the emulator: File, Open Emulator Folder."), "NXDrop Saves", MessageBoxButtons.OK, MessageBoxIcon.Information); return; }
            if (!further.Contains(e.Root)) further.Add(e.Root);
            Store();
            FindEmulators(e);
        }
    }

    // ---- the language ----
    string wanted = "";                             // empty: as Windows
    Control Tongue() {
        var b = Look.Button(Lang.All.First(l => l[0] == Lang.Code)[1], false, null);
        var m = new ContextMenuStrip();
        Action<string, string> add = (code, name) => m.Items.Add(new ToolStripMenuItem(name, null, (s, e) => { if (busy) return; wanted = code; Store(); Again = true; Close(); }) { Checked = wanted == code });
        add("", Lang.T("Same as Windows"));
        foreach (var l in Lang.All) add(l[0], l[1]);
        b.Click += (s, e) => m.Show(b, new Point(0, -m.PreferredSize.Height));
        return b;
    }
    public bool Again;                              // open once more, in the other language
    public static string Wanted(string appData) { try { string p = Path.Combine(appData, "NXDrop", "saves-for-pc.txt"); foreach (string l in File.Exists(p) ? File.ReadAllLines(p) : new string[0]) if (l.StartsWith("language=")) return l.Substring(9); } catch (IOException) { } catch (UnauthorizedAccessException) { } return ""; }

    // ---- what is remembered: names of games, further folders ----
    string Memory { get { return Path.Combine(data, "NXDrop", "saves-for-pc.txt"); } }
    void Recall(Dictionary<ulong, string> n, List<string> f) {
        try {
            foreach (string l in File.Exists(Memory) ? File.ReadAllLines(Memory) : new string[0]) {
                ulong app;
                if (l.StartsWith("folder=")) f.Add(l.Substring(7));
                else if (l.Length > 17 && l[16] == '=' && Note.Hex(l.Substring(0, 16), out app)) n[app] = l.Substring(17);
            }
        } catch (IOException) { } catch (UnauthorizedAccessException) { }
    }
    void Store() {
        try { Directory.CreateDirectory(Path.GetDirectoryName(Memory)); File.WriteAllLines(Memory, new[] { "language=" + wanted }.Concat(further.Select(x => "folder=" + x)).Concat(names.Select(x => x.Key.ToString("X16") + "=" + x.Value))); } catch (IOException) { } catch (UnauthorizedAccessException) { }
    }
}

static class Program {
    public static string Version { get { return string.Join(".", Application.ProductVersion.Split('.').Take(3)); } }
    [DllImport("user32.dll")] static extern bool SetProcessDPIAware();
    static void Begin(string data) {
        Log.Open(data);
        Log.Line("NXDrop Saves " + Version + ", " + Environment.OSVersion + (Environment.Is64BitOperatingSystem ? ", 64 bit" : ", 32 bit") + ", .NET " + Environment.Version + ", language " + Lang.Code + " (Windows: " + System.Globalization.CultureInfo.CurrentUICulture.Name + ")");
    }
    static void Fell(Exception e) {
        Log.Fault("unexpected", e);
        try { using (var h = new Help()) h.ShowDialog(); } catch (Exception) { }
    }
    [STAThread] static void Main(string[] args) {
        Application.SetUnhandledExceptionMode(UnhandledExceptionMode.CatchException);
        Application.ThreadException += (s, e) => Fell(e.Exception);
        AppDomain.CurrentDomain.UnhandledException += (s, e) => Log.Line("FAILED, the end: " + e.ExceptionObject);
        try { SetProcessDPIAware(); } catch (Exception) { }
        Application.EnableVisualStyles();
        Application.SetCompatibleTextRenderingDefault(false);
#if DEMO
        Begin(args[2]);
        for (bool go = true; go;) { Lang.Set(args.Length > 3 ? args[3] : MainWindow.Wanted(args[2])); var w = new MainWindow(new FolderConsole(args[0]), args[1], args[2]); Application.Run(w); go = w.Again; }
#else
        string data = Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData);
        Lang.Set(MainWindow.Wanted(data));
        Begin(data);
        for (bool go = true; go;) { Lang.Set(MainWindow.Wanted(data)); var w = new MainWindow(new ExplorerConsole(), Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments), data); Application.Run(w); go = w.Again; }
#endif
        Log.Line("goodbye");
    }
}

}
