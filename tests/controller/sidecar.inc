// controller/sidecar.inc - included from controller_test.cpp: no main(), no
// check.hpp, no #define LITEUI_IMPLEMENTATION. TEST_CASEs live in namespace
// sidecar_cases.
//
// Characterization of the saved-edits file (SidecarSession: load, save, flush,
// autosave), pinned BEFORE the controller is
// split so the split can be proved not to change it. Every case drives the same
// public calls the panes make (setAdjustment, adjustChanged, setPhotoMeta,
// sliderMoved/endDrag, undo) on a whole App with a real picture in a real folder,
// and looks at the editor's state and at the file on disk.
//
// The branches of SidecarSession::load, and the case that pins each:
//   Absent                          "no saved file"
//   Empty                           "an empty file"
//   TooBig                          "a file over the size cap is never overwritten"
//   Unparsable / Newer / NoSize /
//     SizeChanged / edits invalid   "a file that cannot be applied is kept as .bak"
//   backup fails                    "when the .bak cannot be made the file is blocked"
//   Ok                              "edits come back", "a rating alone"
// The Unreadable branch (locked file, no permission) has no trigger that works
// on every platform and for a user with full rights, so it is not exercised
// here; it shares the `blocked` path with TooBig.
//
// ABOUT THE STATUS TEXT. load() and save() set a status message, and the user must
// still be able to read it afterwards. Two orderings guarantee that, and the cases at
// the end pin them: adoptDecoded() loads the sidecar early (a saved crop has to be
// applied before the picture is built) but ANNOUNCES the outcome last, after the
// refresh that clears the status and the colour notice that would replace it; and
// pump() autosaves AFTER it refreshes, so a refused save is not wiped in the same
// frame. The cases before those read the message where the sidecar code sets it, by
// calling load() / flush() directly, which keeps each of them about one thing.

#include <filesystem>
#include <string>
#include <vector>

namespace sidecar_cases
{
using fixture::HeadlessApp;
using Catch::Approx;

// ---- helpers

// The sidecar's name next to picture `img` (names relative to the rig's folder).
std::string side(const std::string &img) { return img + kSidecarExt; }

float exposure(HeadlessApp &r) { return r.state().editor.adjust.get(AdjId::Exposure); }

// A finished slider change: the same two calls the Adjust pane's setter and
// "the edits changed" path make. The next pump() autosaves it.
void editExposure(HeadlessApp &r, float v)
{
  r.ctl().editor.setAdjustment(AdjId::Exposure, v);
  r.ctl().editor.adjustChanged();
}

// Runs SidecarSession::load() again on the open picture and returns, so its OWN status can
// be read before adoptDecoded()'s "Color:" notice replaces it. The caller writes
// the sidecar it wants loaded after opening the picture, then calls this.
void load(HeadlessApp &r) { r.ctl().sidecar.load(); }

// Another picture to switch to (written once per rig).
std::string other(HeadlessApp &r) { return r.placePng("zz_other.png", 24, 24); }

// Closing a picture and coming back: open `other`, then `a` again.
bool reopen(HeadlessApp &r, const std::string &a)
{
  return r.openNow(other(r)) && r.openNow(a);
}

// A hand-built sidecar for a 64 x 48 picture called a.png.
std::string sidecarText(int version, const std::string &image, const std::string &edits)
{
  std::string s = "{\"app\":\"literoom\",\"version\":" + std::to_string(version);
  if (!image.empty())
    s += ",\"image\":" + image;
  s += ",\"edits\":" + edits + "}";
  return s;
}
const std::string kImg6448 = "{\"name\":\"a.png\",\"width\":64,\"height\":48}";

// ---- Absent, and "touch nothing, write nothing"

TEST_CASE("sidecar: a picture with no saved file opens clean and quiet", "[sidecar_controller]")
{
  HeadlessApp r;
  const std::string a = r.placePng("a.png", 64, 48);
  REQUIRE(r.openNow(a));

  r.ctl().ui.clearStatus();
  load(r);
  const EditorState &e = r.state().editor;
  CHECK(r.status().empty()); // an absent file is the normal case: no message
  CHECK_FALSE(e.sidecar.blocked);
  CHECK(e.sidecar.savedVersion == e.adjust.version()); // pristine: nothing pending
  CHECK(e.photo.meta.isDefault());
  CHECK(e.photo.snapshots.empty());
  CHECK_FALSE(r.ctl().editor.canUndo());
}

TEST_CASE("sidecar: opening a picture and touching nothing writes nothing", "[sidecar_controller]")
{
  HeadlessApp r;
  const std::string a = r.placePng("a.png");
  REQUIRE(r.openNow(a));
  REQUIRE(r.settle());
  CHECK_FALSE(r.folder.exists(side("a.png")));

  REQUIRE(reopen(r, a)); // leaving a picture flushes it: still nothing to flush
  REQUIRE(r.settle());
  CHECK_FALSE(r.folder.exists(side("a.png")));
  CHECK_FALSE(r.folder.exists(side("zz_other.png")));
}

// ---- Writing: when it happens

TEST_CASE("sidecar: a finished edit is autosaved on the next pump", "[sidecar_controller]")
{
  HeadlessApp r;
  const std::string a = r.placePng("a.png");
  REQUIRE(r.openNow(a));

  editExposure(r, 0.5f);
  CHECK_FALSE(r.folder.exists(side("a.png"))); // nothing is written until the pump
  REQUIRE(r.settle());

  REQUIRE(r.folder.exists(side("a.png")));
  CHECK(r.folder.read(side("a.png")).find("\"edits\"") != std::string::npos);
  const EditorState &e = r.state().editor;
  CHECK(e.sidecar.savedVersion == e.adjust.version()); // saved: nothing pending
}

TEST_CASE("sidecar: nothing is written while a drag is in progress", "[sidecar_controller]")
{
  HeadlessApp r;
  const std::string a = r.placePng("a.png");
  REQUIRE(r.openNow(a));

  r.ctl().editor.setAdjustment(AdjId::Exposure, 0.5f);
  r.ctl().editor.sliderMoved(true, false); // the thumb is down: dragging
  // Several frames with the mouse still down: the preview path runs, no file appears.
  CHECK_FALSE(r.pumpUntil([&] { return r.folder.exists(side("a.png")); }, std::chrono::milliseconds(60)));
  CHECK(r.state().editor.chain.dragging);

  r.ctl().chain.endDrag(); // the mouse is up
  REQUIRE(r.settle());
  CHECK(r.folder.exists(side("a.png")));
}

TEST_CASE("sidecar: the picture being replaced keeps its latest edits even with no pump", "[sidecar_controller]")
{
  HeadlessApp r;
  const std::string a = r.placePng("a.png");
  REQUIRE(r.openNow(a));

  editExposure(r, -0.75f); // never pumped: only the adopt of the next picture can save it
  CHECK_FALSE(r.folder.exists(side("a.png")));
  REQUIRE(r.openNow(other(r)));

  REQUIRE(r.folder.exists(side("a.png"))); // adoptDecoded flushed it
  CHECK_FALSE(r.folder.exists(side("zz_other.png")));
}

// ---- Reading: Ok

TEST_CASE("sidecar: edits come back when the picture is opened again", "[sidecar_controller]")
{
  HeadlessApp r;
  const std::string a = r.placePng("a.png");
  REQUIRE(r.openNow(a));
  editExposure(r, 0.5f);
  REQUIRE(r.settle());

  REQUIRE(reopen(r, a));
  CHECK(exposure(r) == Approx(0.5f).margin(1e-4));
  CHECK_FALSE(r.state().editor.sidecar.blocked);
  CHECK(r.state().editor.sidecar.savedVersion == r.state().editor.adjust.version()); // no rewrite is pending

  // The history is not saved: the file's edits become ONE step ("Saved edits") above
  // the untouched picture, and the picture opens on it.
  CHECK(r.state().editor.adjust.historySize() == 2);
  CHECK(r.ctl().editor.canUndo());

  r.ctl().ui.clearStatus();
  load(r);
  CHECK(r.status() == "Restored saved edits");
  CHECK_FALSE(r.statusIsError());

  r.ctl().editor.undo();
  CHECK(exposure(r) == Approx(0.0f).margin(1e-6)); // "Original" is still one step back
}

TEST_CASE("sidecar: what is saved is the newest history step, not the one on screen", "[sidecar_controller]")
{
  HeadlessApp r;
  const std::string a = r.placePng("a.png");
  REQUIRE(r.openNow(a));
  editExposure(r, 0.5f);
  REQUIRE(r.settle());

  r.ctl().editor.undo(); // back to "Original" on screen
  REQUIRE(exposure(r) == Approx(0.0f).margin(1e-6));
  REQUIRE(r.openNow(other(r))); // leaving saves again

  REQUIRE(r.openNow(a));
  CHECK(exposure(r) == Approx(0.5f).margin(1e-4)); // the edits above "Original" survived
}

TEST_CASE("sidecar: a rating alone is restored but is not announced as edits", "[sidecar_controller]")
{
  HeadlessApp r;
  const std::string a = r.placePng("a.png");
  REQUIRE(r.openNow(a));
  PhotoMeta m;
  m.rating = 3;
  r.ctl().photo.setPhotoMeta(m, "Rated 3");
  CHECK(r.state().editor.sidecar.metaDirty);
  REQUIRE(r.settle()); // metaDirty is autosaved like an edit
  REQUIRE(r.folder.exists(side("a.png")));

  REQUIRE(reopen(r, a));
  CHECK(r.state().editor.photo.meta.rating == 3);
  CHECK(exposure(r) == Approx(0.0f).margin(1e-6));
  CHECK_FALSE(r.ctl().editor.canUndo()); // neutral edits stay a single history step
  r.ctl().ui.clearStatus();
  load(r);
  CHECK(r.status().empty()); // "Restored saved edits" is only for real edits
}

// ---- Empty

TEST_CASE("sidecar: an empty file is ignored, is not backed up and is replaced by the next save", "[sidecar_controller]")
{
  HeadlessApp r;
  const std::string a = r.placePng("a.png");
  REQUIRE(r.openNow(a));
  r.folder.writeText(side("a.png"), "");
  load(r);

  CHECK(r.status() == "Ignored saved edits: the file is empty");
  CHECK(r.statusIsError());
  CHECK_FALSE(r.state().editor.sidecar.blocked); // it held nothing to lose
  CHECK_FALSE(r.folder.exists(side("a.png") + ".bak"));

  editExposure(r, 0.25f);
  REQUIRE(r.settle());
  CHECK_FALSE(r.folder.read(side("a.png")).empty()); // saving over it is allowed
}

// ---- TooBig: blocked, never overwritten

TEST_CASE("sidecar: a file over the size cap is never overwritten until the picture is reopened",
          "[sidecar_controller]")
{
  HeadlessApp r;
  const std::string a = r.placePng("a.png");
  const std::string sc = r.folder.writeText(side("a.png"), "x");
  std::error_code ec;
  std::filesystem::resize_file(fsPath(sc), static_cast<std::uintmax_t>(kMaxSidecarBytes) + 1, ec); // sparse
  REQUIRE_FALSE(ec);
  const auto big = std::filesystem::file_size(fsPath(sc));

  REQUIRE(r.openNow(a));
  CHECK(r.state().editor.sidecar.blocked);
  load(r);
  CHECK(r.statusIsError());
  CHECK(r.status().find("Changes won't be saved: saved edits unreadable (") == 0);

  editExposure(r, 0.5f);
  r.ctl().sidecar.flush(); // what the pump's autosave calls, minus the refresh that wipes the message
  CHECK(r.status() == "Not saved: its saved edits couldn't be read. Reopen the picture");
  REQUIRE(r.settle());
  CHECK(std::filesystem::file_size(fsPath(sc)) == big); // untouched
  CHECK(r.state().editor.sidecar.savedVersion == r.state().editor.adjust.version()); // "seen": no retry every frame

  REQUIRE(r.openNow(other(r))); // leaving the picture does not write it either
  CHECK(std::filesystem::file_size(fsPath(sc)) == big);

  std::filesystem::remove(fsPath(sc)); // the user fixed the file...
  REQUIRE(r.openNow(a));               // ...and reopens the picture
  CHECK_FALSE(r.state().editor.sidecar.blocked);
  editExposure(r, 0.5f);
  REQUIRE(r.settle());
  CHECK(r.folder.exists(side("a.png")));
  CHECK(std::filesystem::file_size(fsPath(sc)) < 100000);
}

// ---- Unusable: kept as .bak, opens clean

TEST_CASE("sidecar: a file that cannot be applied is kept as .bak and the picture opens clean",
          "[sidecar_controller]")
{
  struct Bad
  {
    const char *label;
    std::string text;
    std::string why; // the part of the status that names the reason ("" = the parser's own words)
  };
  const std::vector<Bad> bad = {
      {"not json", "{this is not json", ""},
      {"newer version", sidecarText(2, kImg6448, "{}"), "made by a newer Literoom"},
      {"no picture size", sidecarText(1, "", "{}"), "the picture's size has changed"},
      {"another picture size",
       sidecarText(1, "{\"name\":\"a.png\",\"width\":65,\"height\":48}", "{}"),
       "the picture's size has changed"},
      {"edits that do not parse", sidecarText(1, kImg6448, "\"nope\""), "unreadable"},
  };

  for (const Bad &b : bad)
  {
    INFO(b.label);
    HeadlessApp r;
    const std::string a = r.placePng("a.png", 64, 48);
    REQUIRE(r.openNow(a));
    r.folder.writeText(side("a.png"), b.text);
    load(r);

    CHECK(r.statusIsError());
    CHECK(r.status().find("Ignored saved edits: ") == 0);
    CHECK(r.status().find("(old file kept as .bak)") != std::string::npos);
    if (!b.why.empty())
      CHECK(r.status() == "Ignored saved edits: " + b.why + " (old file kept as .bak)");
    CHECK_FALSE(r.state().editor.sidecar.blocked); // it opens clean, and saving is allowed
    CHECK(exposure(r) == Approx(0.0f).margin(1e-6));
    REQUIRE(r.folder.exists(side("a.png") + ".bak"));
    CHECK(r.folder.read(side("a.png") + ".bak") == b.text); // an exact copy
    CHECK(r.folder.read(side("a.png")) == b.text);          // the original stays until the next save

    editExposure(r, 0.5f);
    REQUIRE(r.settle());
    CHECK(r.folder.read(side("a.png")) != b.text);          // replaced by a valid file...
    CHECK(r.folder.read(side("a.png") + ".bak") == b.text); // ...while the .bak keeps the old one
  }
}

TEST_CASE("sidecar: the first .bak is the one that is kept", "[sidecar_controller]")
{
  HeadlessApp r;
  const std::string a = r.placePng("a.png");
  REQUIRE(r.openNow(a));
  r.folder.writeText(side("a.png"), "{broken");
  r.folder.writeText(side("a.png") + ".bak", "OLDER COPY");
  load(r);

  CHECK(r.status().find("Ignored saved edits: ") == 0);
  CHECK_FALSE(r.state().editor.sidecar.blocked);
  CHECK(r.folder.read(side("a.png") + ".bak") == "OLDER COPY"); // never overwritten
}

TEST_CASE("sidecar: when the .bak cannot be made the picture is blocked instead", "[sidecar_controller]")
{
  // A picture name that leaves its sidecar name at 254 characters: the sidecar
  // exists, but "<sidecar>.bak" is 258, over the 255-character limit of a file
  // name, so the copy fails on every common file system (and for any user).
  const std::string name = std::string(236, 'x') + ".png";
  HeadlessApp r;
  const std::string a = r.placePng(name, 64, 48);
  if (!r.folder.exists(name))
    SKIP("this file system does not accept 254-character file names");
  REQUIRE(r.openNow(a));
  r.folder.writeText(side(name), "{broken");
  if (!r.folder.exists(side(name)))
    SKIP("this file system does not accept 254-character file names");
  load(r);

  CHECK(r.state().editor.sidecar.blocked);
  CHECK(r.statusIsError());
  CHECK(r.status() == "Changes won't be saved: saved edits unreadable (can't back up the old file)");

  editExposure(r, 0.5f);
  REQUIRE(r.settle());
  CHECK(r.folder.read(side(name)) == "{broken"); // never overwritten
}

// ---- The outcome of a load, as a value (SidecarSession::loadFile)
// load() = loadFile() + announce(). The outcome says how it went without going
// through the status line, so these cases need no known-issue workarounds.

TEST_CASE("sidecar: loadFile returns how the load ended and leaves the status line alone", "[sidecar_controller]")
{
  using K = SidecarLoad;
  struct Row
  {
    const char *label;
    std::string text; // the file ("" = no file at all, "<empty>" = an empty file)
    K kind;
    std::string why;
  };
  const std::vector<Row> rows = {
      {"no file", "", K::Absent, ""},
      {"an empty file", "<empty>", K::Empty, ""},
      {"not json", "{this is not json", K::Ignored, "*"}, // "*" = the parser's own words
      {"newer version", sidecarText(2, kImg6448, "{}"), K::Ignored, "made by a newer Literoom"},
      {"another picture size", sidecarText(1, "{\"name\":\"a.png\",\"width\":65,\"height\":48}", "{}"),
       K::Ignored, "the picture's size has changed"},
      {"edits that do not parse", sidecarText(1, kImg6448, "\"nope\""), K::Ignored, "unreadable"},
  };
  for (const Row &row : rows)
  {
    INFO(row.label);
    HeadlessApp r;
    const std::string a = r.placePng("a.png", 64, 48);
    REQUIRE(r.openNow(a));
    if (row.text == "<empty>")
      r.folder.writeText(side("a.png"), "");
    else if (!row.text.empty())
      r.folder.writeText(side("a.png"), row.text);

    r.ctl().ui.setStatus("untouched", false);
    const SidecarLoadResult res = r.ctl().sidecar.loadFile();

    CHECK(res.kind == row.kind);
    if (row.why != "*")
      CHECK(res.why == row.why);
    else
      CHECK_FALSE(res.why.empty());
    CHECK(r.status() == "untouched"); // loadFile() never touches the status line
    CHECK_FALSE(r.state().editor.sidecar.blocked); // none of these locks the picture
  }
}

TEST_CASE("sidecar: loadFile reports Blocked for a file it cannot read, and Restored for edits", "[sidecar_controller]")
{
  HeadlessApp r;
  const std::string a = r.placePng("a.png");
  const std::string sc = r.folder.writeText(side("a.png"), "x");
  std::error_code ec;
  std::filesystem::resize_file(fsPath(sc), static_cast<std::uintmax_t>(kMaxSidecarBytes) + 1, ec);
  REQUIRE_FALSE(ec);
  REQUIRE(r.openNow(a));

  SidecarLoadResult res = r.ctl().sidecar.loadFile();
  CHECK(res.kind == SidecarLoad::Blocked);
  CHECK_FALSE(res.why.empty());
  CHECK(r.state().editor.sidecar.blocked); // the outcome AND the state agree

  std::filesystem::remove(fsPath(sc));
  res = r.ctl().sidecar.loadFile(); // the user fixed it: loading again unblocks
  CHECK(res.kind == SidecarLoad::Absent);
  CHECK_FALSE(r.state().editor.sidecar.blocked);

  editExposure(r, 0.5f);
  REQUIRE(r.settle());
  res = r.ctl().sidecar.loadFile();
  CHECK(res.kind == SidecarLoad::Restored);
  CHECK(exposure(r) == Approx(0.5f).margin(1e-4));
}

TEST_CASE("sidecar: a rating alone loads as RestoredNeutral, and announce() stays quiet for it", "[sidecar_controller]")
{
  HeadlessApp r;
  const std::string a = r.placePng("a.png");
  REQUIRE(r.openNow(a));
  PhotoMeta m;
  m.rating = 4;
  r.ctl().photo.setPhotoMeta(m, "Rated 4");
  REQUIRE(r.settle());

  const SidecarLoadResult res = r.ctl().sidecar.loadFile();
  CHECK(res.kind == SidecarLoad::RestoredNeutral);
  CHECK(r.state().editor.photo.meta.rating == 4);

  r.ctl().ui.setStatus("untouched", false);
  r.ctl().sidecar.announce(res);
  CHECK(r.status() == "untouched");

  r.ctl().sidecar.announce({SidecarLoad::Restored, {}});
  CHECK(r.status() == "Restored saved edits");
}

// ---- The dirty flags: what makes autosave write

TEST_CASE("sidecar: a changed rating or snapshot list is written by autosave, and clears its flag", "[sidecar_controller]")
{
  HeadlessApp r;
  const std::string a = r.placePng("a.png");
  REQUIRE(r.openNow(a));
  const SidecarState &sc = r.state().editor.sidecar;
  CHECK_FALSE(sc.metaDirty);
  CHECK_FALSE(sc.snapshotsDirty);

  r.ctl().photo.addSnapshot();
  CHECK(sc.snapshotsDirty);
  CHECK_FALSE(r.folder.exists(side("a.png"))); // marked, not written yet
  REQUIRE(r.settle());
  CHECK_FALSE(sc.snapshotsDirty);
  REQUIRE(r.folder.exists(side("a.png")));
  CHECK(r.folder.read(side("a.png")).find("\"snapshots\"") != std::string::npos);

  PhotoMeta m;
  m.rating = 2;
  r.ctl().photo.setPhotoMeta(m, "Rated 2");
  CHECK(sc.metaDirty);
  REQUIRE(r.settle());
  CHECK_FALSE(sc.metaDirty);
  CHECK(r.folder.read(side("a.png")).find("\"rating\"") != std::string::npos);

  // The same flags are cleared by a direct save, and flush() writes only when something is pending.
  r.ctl().sidecar.markMetaDirty();
  CHECK(sc.metaDirty);
  r.ctl().sidecar.flush();
  CHECK_FALSE(sc.metaDirty);
}

// ---- What the user actually sees
// The status line after a real open and a real edit, not read from inside load().

// A sparse file over the size cap: a sidecar that cannot be read.
std::string tooBigSidecar(HeadlessApp &r)
{
  const std::string sc = r.folder.writeText(side("a.png"), "x");
  std::error_code ec;
  std::filesystem::resize_file(fsPath(sc), static_cast<std::uintmax_t>(kMaxSidecarBytes) + 1, ec);
  REQUIRE_FALSE(ec);
  return sc;
}

TEST_CASE("sidecar: a warning about the saved edits is still on the status line once the picture is open",
          "[sidecar_controller]")
{
  struct Row
  {
    const char *label;
    std::string text; // written before the picture is opened; "<big>" = over the size cap
    std::string expect;
    bool atStart; // the message starts with `expect` (else it equals it)
  };
  const std::vector<Row> rows = {
      {"unreadable", "<big>", "Changes won't be saved: saved edits unreadable (", true},
      {"not json", "{this is not json", "Ignored saved edits: ", true},
      {"newer version", sidecarText(2, kImg6448, "{}"),
       "Ignored saved edits: made by a newer Literoom (old file kept as .bak)", false},
      {"empty", "", "Ignored saved edits: the file is empty", false},
  };
  for (const Row &row : rows)
  {
    INFO(row.label);
    HeadlessApp r;
    const std::string a = r.placePng("a.png", 64, 48);
    if (row.text == "<big>")
      tooBigSidecar(r);
    else
      r.folder.writeText(side("a.png"), row.text);

    REQUIRE(r.openNow(a));
    CHECK(r.statusIsError());
    if (row.atStart)
      CHECK(r.status().rfind(row.expect, 0) == 0);
    else
      CHECK(r.status() == row.expect);
    CHECK(r.status().rfind("Color: ", 0) != 0); // not replaced by the colour notice
  }
}

TEST_CASE("sidecar: restored edits are announced when the picture is opened again", "[sidecar_controller]")
{
  HeadlessApp r;
  const std::string a = r.placePng("a.png");
  REQUIRE(r.openNow(a));
  editExposure(r, 0.5f);
  REQUIRE(r.settle());

  REQUIRE(reopen(r, a));
  CHECK(r.status() == "Restored saved edits");
  CHECK_FALSE(r.statusIsError());
}

TEST_CASE("sidecar: when the saved edits have nothing to say the colour notice is shown", "[sidecar_controller]")
{
  HeadlessApp r;
  const std::string a = r.placePng("a.png");
  REQUIRE(r.openNow(a)); // no sidecar at all
  CHECK(r.status().rfind("Color: ", 0) == 0);
  CHECK_FALSE(r.statusIsError());

  PhotoMeta m;
  m.rating = 3; // a rating alone is a sidecar with no edits: also nothing to announce
  r.ctl().photo.setPhotoMeta(m, "Rated 3");
  REQUIRE(r.settle());
  REQUIRE(reopen(r, a));
  CHECK(r.status().rfind("Color: ", 0) == 0);
}

TEST_CASE("sidecar: a save that is refused is reported, and the report survives the refresh", "[sidecar_controller]")
{
  HeadlessApp r;
  const std::string a = r.placePng("a.png");
  const std::string sc = tooBigSidecar(r);
  const auto big = std::filesystem::file_size(fsPath(sc));
  REQUIRE(r.openNow(a));

  editExposure(r, 0.5f);
  REQUIRE(r.settle());
  CHECK(r.statusIsError());
  CHECK(r.status() == "Not saved: its saved edits couldn't be read. Reopen the picture");
  CHECK(std::filesystem::file_size(fsPath(sc)) == big); // and still never overwritten

  editExposure(r, 0.9f); // the next edit clears the line, and the refusal is reported again
  REQUIRE(r.settle());
  CHECK(r.status() == "Not saved: its saved edits couldn't be read. Reopen the picture");
}

TEST_CASE("sidecar: the report of a refused save survives a drag, and a large picture's deferred render",
          "[sidecar_controller][threaded]")
{
  // A drag: the save happens when the thumb is released.
  {
    HeadlessApp r;
    const std::string a = r.placePng("a.png");
    tooBigSidecar(r);
    REQUIRE(r.openNow(a));
    r.ctl().editor.setAdjustment(AdjId::Exposure, 0.5f);
    r.ctl().editor.sliderMoved(true, false);
    r.ctl().chain.endDrag();
    REQUIRE(r.settle());
    CHECK(r.status() == "Not saved: its saved edits couldn't be read. Reopen the picture");
  }
  // A large picture: the full render lands on a later frame than the save.
  {
    HeadlessApp r;
    const std::string a = r.placePng("a.png", 1700, 400);
    tooBigSidecar(r);
    REQUIRE(r.openNow(a));
    editExposure(r, 0.5f);
    REQUIRE(r.settle());
    CHECK(r.status() == "Not saved: its saved edits couldn't be read. Reopen the picture");
  }
}

TEST_CASE("sidecar: a save that works adds no message and clears a stale one", "[sidecar_controller]")
{
  HeadlessApp r;
  const std::string a = r.placePng("a.png");
  REQUIRE(r.openNow(a));
  r.ctl().ui.setStatus("a stale message", false);
  editExposure(r, 0.5f);
  REQUIRE(r.settle());
  CHECK(r.folder.exists(side("a.png"))); // it was saved...
  CHECK(r.status().empty());             // ...silently, and the stale message is gone
}
} // namespace sidecar_cases
