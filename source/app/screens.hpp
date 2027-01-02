// NXDrop: the screens, in the manner of the console's own System Settings.
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "app/core.hpp"
#include "platform/platform.hpp"
#include "ui/gfx.hpp"

namespace nxd {

class Screens {
public:
    Screens(Core& core, Gfx& gfx) : c_(core), g_(gfx) {}
    ~Screens();
    void frame(const plat::Input& in);      // reads the buttons and draws one picture
    bool closing() const { return closing_; }
    void reopen() { closing_ = false; }     // only for the tests
    std::string startAfter;                 // a program to start once NXDrop has closed

private:
    enum Page { Usb, Wifi, SavesPage, GamesPage, Files, Options, About, kPages };
    struct Look { Color back, side, text, dim, line, accent, field, focusA, focusB, box, good, bad, warn, bar; bool dark; };
    struct Button { std::string text; std::function<void()> act; bool danger = false; bool disabled = false; };
    struct Choice { std::string icon, text; std::function<void()> act; bool danger = false; };
    struct Dialog {                         // a question or a message; buttons at the foot
        std::string title, text, small;     // small: below, in small letters
        std::string firm;                   // between them: what nobody should overlook
        std::vector<Button> buttons;
        int focus = 0;
        bool escape = true;                 // B closes it
        u32 tag = 0;                        // a device that asks: the question goes when the device does
        bool steps = false;                 // a list: starts at the left
        double since = 0;                   // came by itself at this time: buttons count a moment later
    };
    struct Menu { std::string title; std::vector<Choice> items; int focus = 0; float scroll = 0; };

    // input
    bool hit(u32 b) const { return (now_ & b) != 0; }
    bool tapped(Rect r) const { return tap_ && r.has(tapX_, tapY_); }
    void go(Page p);
    // drawing
    void header();
    void sidebar(bool active);
    void footer();
    void hint(const char* button, const std::string& text, u32 press);
    void focusRing(Rect r, float radius = 4);
    void usbPage(Rect r, bool active);
    void waitingView(Rect r, const Hub::View& v);
    void connectedView(Rect r, const Hub::View& v, bool active);
    void jobRow(Rect r, const Job& j);
    void filesPage(Rect r, bool active);
    // USB drives (drivepage.cpp)
    void driveNews();
    void eject(const Volume& v);
    void driveHelp();
    bool driveAt(const std::string& path, Volume* v = nullptr);     // is this path on a USB drive that is there?
    std::string placeText(const std::string& path);                 // "SD Card/Games", "SanDisk Ultra/Games"
    void pickPlace(const std::string& title, std::function<void(std::string place)> then);      // SD card or a drive; asks only if there is a drive
    bool isDriveRow(size_t i) const { return dir_ == "/" && Volumes::isDrive("/" + list_[i].name); }
    void wifiPage(Rect r, bool active);     // wifipage.cpp
    void codePicture(Rect r, const std::string& text);
    void nintendoBox();
    void wifiNews();
    void settingsPage(Rect r, bool active);
    void languageMenu();
    void aboutPage(Rect r, bool active);
    static std::string noPiracy();
    void troubleBox();
    void updateNews(const Updater::View& v);
    void updateBox();
    void askOlder();
    void gamesPage(Rect r, bool active);    // gamespage.cpp
    void packBox();
    void packChoice(const Packer::View& v);
    void askBackup(u64 game);
    // saves (savespage.cpp)
    void savesPage(Rect r, bool active);
    void backupList(Rect r, bool active);
    void saveMenu();
    void moreMenu();
    void transferMenu();
    void backupMenu(const Backup& b);
    void pickBackup(const Saves::Row& r);
    void askRestore(const Backup& b, const SaveKey& to);
    void pickUser(const std::string& title, const SaveNote& n, std::function<void(SaveKey)> then);
    void sendSaves(std::vector<SaveKey> what);
    void saveNews();                        // things that ask for an answer by themselves
    std::vector<SaveKey> chosenSaves();
    SDL_Texture* gameIcon(u64 app);
    void saveBox();
    void linkBox();
    Rect linkFrame(const std::string& title, float h);
    void stepRows(Rect r, const std::vector<std::string>& steps, Color back);
    bool saveBusy(), linkOn();
    void questionBox(size_t more);      // more: how many questions wait behind it
    void dialogBox();
    void menuBox();
    void workBox();
    void shade();
    int buttonRow(Rect box, const std::vector<Button>& b, int focus, bool active);   // index pressed, or -1
    void scrollbar(Rect r, float scroll, float content);
    void dragList(Rect r, float& scroll, float content);
    // files
    void openFolder(const std::string& p, const std::string& select = "");
    void reload() { openFolder(dir_, cur_ < int(list_.size()) && cur_ >= 0 ? list_[size_t(cur_)].name : ""); }
    void activate(int i);
    void fileMenu();
    std::vector<std::string> chosen();
    void askDelete();
    void rename();
    void newFolder();
    void details();
    void message(std::string title, std::string text);
    void tryClose();

    Core& c_;
    Gfx& g_;
    Look l_{};
    double t_ = 0;
    Page page_ = Usb;
    bool canEnter_ = false;                 // is there anything to choose in the page?
    bool inside_ = false;                   // is the focus in the page (true) or in the list on the left?
    bool closing_ = false;
    u32 now_ = 0, held_ = 0, repeat_ = 0;
    double repeatAt_ = 0;
    bool tap_ = false, dragging_ = false, touching_ = false;
    float tapX_ = 0, tapY_ = 0, startX_ = 0, startY_ = 0, dragY_ = 0, dragV_ = 0;
    float hintX_ = 0;
    std::vector<std::pair<Rect, u32>> hints_, oldHints_;

    plat::Status status_;
    double statusAt_ = -10;
    bool systemDark_ = false;
    int history_ = 0;
    int aboutCur_ = 0;                      // 0: updates, 1: the older version, 2: how to report a fault
    float historyScroll_ = 0;

    std::string dir_;                       // empty: not read yet
    std::vector<Entry> list_;
    std::vector<bool> marked_;
    std::map<std::string, std::string> lastIn_;   // which entry was open in a folder
    int cur_ = 0;
    float scroll_ = 0;
    std::string listError_;
    std::vector<std::string> clip_;
    bool clipCut_ = false, jobSeen_ = false;
    u32 filesSeen_ = 0, drivesSeen_ = 1;
    std::vector<Volume> drives_;            // as of this picture
    std::string ejected_;                   // the disk that was let go a moment ago
    double firstAt_ = 0;
    double reloadedAt_ = 0;

    std::vector<Saves::Row> saves_;
    std::vector<Backup> backups_;
    std::map<SaveKey, bool> saveMarks_;
    u32 savesSeen_ = 0;
    int saveCur_ = -2, backupCur_ = 0;      // -2 and -1: the two fields above the list
    float saveScroll_ = 0, backupScroll_ = 0;
    bool allBackups_ = false, askedInterrupted_ = false;
    std::map<u64, std::pair<SDL_Texture*, double>> gameIcons_;
    std::vector<bool> offerMarks_;
    int linkCur_ = 0, linkFocus_ = 1, linkStep_ = 0;
    float linkScroll_ = 0;
    u32 spoken_ = 0;                        // languageChanges() at the last picture
    size_t linkUser_ = 0;                   // 0: everybody keeps their own; otherwise the user with this number
    bool linkNames_ = false;
    struct OtherGame { bool sending = false; std::string there; };
    std::unique_ptr<OtherGame> otherGame_;  // the box that explains why two consoles can't meet

    std::vector<Game> games_;
    u32 gamesSeen_ = 0;
    int gameCur_ = 0, packFocus_ = -1;      // -1: the button that goes on
    float gameScroll_ = 0;
    Wanted wanted_;
    u64 packSize_ = 0;
    std::pair<u64, int> packSizeOf_{0, -1};
    u32 cardSeen_ = 0;                      // the game card in the slot
    double cardAt_ = 0, cardNew_ = 0;

    int wifiCur_ = 0;
    double pageSince_ = 0, nintendoAt_ = -100;
    bool flight_ = false, blocking_ = false;
    u32 askedFor_ = 0;
    std::string qrText_;
    std::vector<std::vector<bool>> qr_;

    int option_ = 0;
    std::vector<Dialog> dialogs_;
    std::unique_ptr<Menu> menu_;
    Question q_;
    int qFocus_ = 0;
    bool qAll_ = false;
    SDL_Texture* qIcon_ = nullptr;
    u32 qIconOf_ = 0;
    double qSince_ = 0;
};

}  // namespace nxd
