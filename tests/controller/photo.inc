// controller/photo.inc - included from controller_test.cpp: no main(), no
// check.hpp, no #define LITEUI_IMPLEMENTATION. TEST_CASEs live in namespace
// photo_cases.
//
// Characterization of what the editor records ABOUT a picture, as opposed to what it
// does to its pixels: the rating / flag / colour label, the named snapshots, Sync
// Settings and the batch rating that reaches other selected pictures, and the Info
// pane's camera data and colour-space tag. All of it is saved in the sidecar but none
// of it is an edit (no undo step, adjust.version() does not move) except RESTORING a
// snapshot, which is one.
//
// The batch cases open a real folder of three pictures and let the Sync Settings
// worker patch the other two sidecars on disk, then read them back.

#include <string>
#include <vector>

namespace photo_cases
{
using fixture::HeadlessApp;
using Catch::Approx;

const EditorState &ed(HeadlessApp &r) { return r.state().editor; }
const PhotoMeta &meta(HeadlessApp &r) { return r.state().editor.photo.meta; }

// Three pictures picked together in the Open dialog (a one-file pick does not scan its
// folder), `a` open and the whole strip selected.
void openFolderSelectAll(HeadlessApp &r)
{
  const std::string a = r.placePng("a.png", 40, 30);
  const std::string b = r.placePng("b.png", 40, 30);
  const std::string c = r.placePng("c.png", 40, 30);
  r.dlg->openFilesAnswer = {a, b, c};
  r.ctl().library.openImages();
  REQUIRE(r.pumpUntil([&] { return !r.app.workers.decode.outstanding(); }));
  REQUIRE(r.settle());
  REQUIRE(r.isOpen(a));
  REQUIRE(r.state().library.film.files.size() == 3);
  r.ctl().library.selectAll();
  REQUIRE(r.ctl().library.selectedOthers().size() == 2); // never the open picture itself
}

// ---- Rating, flag, colour label

TEST_CASE("photo: rating, flagging and labelling need a picture", "[photo_controller]")
{
  HeadlessApp r;
  r.ctl().photo.ratePhoto(3);
  CHECK(r.statusIsError());
  CHECK(r.status() == "Open a picture first");
  r.ctl().ui.clearStatus();
  r.ctl().photo.flagPhoto(PhotoFlag::Pick);
  CHECK(r.status() == "Open a picture first");
  r.ctl().ui.clearStatus();
  r.ctl().photo.labelPhoto(2);
  CHECK(r.status() == "Open a picture first");
}

TEST_CASE("photo: a rating is not an edit, toggles when chosen again, and is clamped", "[photo_controller]")
{
  HeadlessApp r;
  REQUIRE(r.openNow(r.placePng("a.png", 64, 48)));
  r.ctl().ui.clearStatus();
  const size_t steps = ed(r).adjust.historySize();
  const auto version = ed(r).adjust.version();

  r.ctl().photo.ratePhoto(3);
  CHECK(meta(r).rating == 3);
  CHECK(r.status() == "Rating: " + starsText(3));
  CHECK_FALSE(r.statusIsError());
  CHECK(ed(r).sidecar.metaDirty);
  CHECK(ed(r).adjust.historySize() == steps); // no undo step
  CHECK(ed(r).adjust.version() == version);   // and the edits did not move

  r.ctl().photo.ratePhoto(3); // choosing the value it already has clears it
  CHECK(meta(r).rating == 0);
  CHECK(r.status() == "Rating cleared");

  r.ctl().photo.ratePhoto(kMaxRating + 10);
  CHECK(meta(r).rating == kMaxRating);
  r.ctl().photo.ratePhoto(-4); // below zero is "no rating"
  CHECK(meta(r).rating == 0);
}

TEST_CASE("photo: flags and labels toggle the same way", "[photo_controller]")
{
  HeadlessApp r;
  REQUIRE(r.openNow(r.placePng("a.png", 64, 48)));

  r.ctl().photo.flagPhoto(PhotoFlag::Pick);
  CHECK(meta(r).flag == PhotoFlag::Pick);
  CHECK(r.status() == "Flagged as pick");
  r.ctl().photo.flagPhoto(PhotoFlag::Pick);
  CHECK(meta(r).flag == PhotoFlag::None);
  CHECK(r.status() == "Flag cleared");
  r.ctl().photo.flagPhoto(PhotoFlag::Reject);
  CHECK(meta(r).flag == PhotoFlag::Reject);
  CHECK(r.status() == "Flagged as rejected");
  r.ctl().photo.flagPhoto(PhotoFlag::None);
  CHECK(meta(r).flag == PhotoFlag::None);

  r.ctl().photo.labelPhoto(2);
  CHECK(meta(r).label == 2);
  CHECK(r.status() == std::string("Label: ") + kLabelDisplay[1]);
  r.ctl().photo.labelPhoto(2);
  CHECK(meta(r).label == 0);
  CHECK(r.status() == "Label cleared");
  r.ctl().photo.labelPhoto(kLabelCount + 5);
  CHECK(meta(r).label == kLabelCount);
  CHECK(r.status() == std::string("Label: ") + kLabelDisplay[kLabelCount - 1]);
}

TEST_CASE("photo: choosing what is already set changes and says nothing", "[photo_controller]")
{
  HeadlessApp r;
  REQUIRE(r.openNow(r.placePng("a.png", 64, 48)));
  r.ctl().ui.clearStatus();
  r.ctl().photo.flagPhoto(PhotoFlag::None); // already None
  r.ctl().photo.ratePhoto(0);               // already unrated
  r.ctl().photo.labelPhoto(0);              // already no label
  CHECK(r.status().empty());
  CHECK_FALSE(ed(r).sidecar.metaDirty);
  CHECK(meta(r).isDefault());
}

TEST_CASE("photo: the open picture's strip entry follows its rating", "[photo_controller]")
{
  HeadlessApp r;
  REQUIRE(r.open(r.placePng("a.png", 40, 30)));
  const FilmStrip &film = r.state().library.film;
  REQUIRE(film.current >= 0);
  r.ctl().photo.ratePhoto(4);
  CHECK(film.files[static_cast<size_t>(film.current)].meta.rating == 4);
  r.ctl().photo.flagPhoto(PhotoFlag::Pick);
  CHECK(film.files[static_cast<size_t>(film.current)].meta.flag == PhotoFlag::Pick);
}

TEST_CASE("photo: a rating reaches every selected picture, on the worker, and the open one at once",
          "[photo_controller][threaded]")
{
  HeadlessApp r;
  openFolderSelectAll(r);

  r.ctl().photo.ratePhoto(2);
  CHECK(meta(r).rating == 2); // the open picture is changed at once...
  CHECK(r.status().find("Rating: " + starsText(2)) == 0);
  CHECK(r.status().find("updating 2 selected photo(s)...") != std::string::npos); // ...the others in the background
  CHECK(r.app.workers.sync.outstanding());
  REQUIRE(r.settle());

  CHECK(r.status() == "Updated 2 selected photo(s)");
  CHECK_FALSE(r.statusIsError());
  const FilmStrip &film = r.state().library.film;
  for (const FilmEntry &f : film.files)
    CHECK(f.meta.rating == 2); // the strip learns the result when the batch ends
  CHECK(r.folder.read("b.png" + std::string(kSidecarExt)).find("\"rating\"") != std::string::npos);
  CHECK(r.folder.read("c.png" + std::string(kSidecarExt)).find("\"rating\"") != std::string::npos);
  CHECK_FALSE(film.files[0].edited); // a rating alone sets no "has edits" dot
}

TEST_CASE("photo: only one batch runs at a time", "[photo_controller][threaded]")
{
  HeadlessApp r;
  openFolderSelectAll(r);
  r.ctl().photo.ratePhoto(1);
  REQUIRE(r.app.workers.sync.outstanding());

  const int before = meta(r).rating;
  r.ctl().photo.ratePhoto(5); // the first batch is still running
  CHECK(meta(r).rating == before); // nothing changed, not even the open picture
  REQUIRE(r.settle());
}

// ---- Sync Settings

TEST_CASE("photo: Sync Settings needs a picture and other selected pictures", "[photo_controller]")
{
  HeadlessApp r;
  r.ctl().photo.syncSettings(); // no picture: silently nothing
  CHECK(r.status().empty());

  REQUIRE(r.openNow(r.placePng("a.png", 64, 48)));
  r.ctl().ui.clearStatus();
  r.ctl().photo.syncSettings();
  CHECK(r.statusIsError());
  CHECK(r.status() == "Select other photos in the filmstrip first (Ctrl+click, Shift+click)");
}

TEST_CASE("photo: Sync Settings copies the open picture's edits to the selected ones", "[photo_controller][threaded]")
{
  HeadlessApp r;
  openFolderSelectAll(r);
  r.ctl().editor.setAdjustment(AdjId::Exposure, 0.75f);
  r.ctl().editor.adjustChanged();
  REQUIRE(r.settle());

  r.ctl().photo.syncSettings();
  CHECK(r.status() == "Syncing settings to 2 photo(s)...");
  REQUIRE(r.settle());
  CHECK(r.status() == "Synced settings to 2 photo(s)");
  CHECK_FALSE(r.statusIsError());

  const FilmStrip &film = r.state().library.film;
  CHECK(film.files[1].edited); // the strip's "has edits" dot, for the ones that were written
  CHECK(film.files[2].edited);
  CHECK(r.folder.read("b.png" + std::string(kSidecarExt)).find("\"edits\"") != std::string::npos);
  CHECK(r.folder.read("c.png" + std::string(kSidecarExt)).find("\"edits\"") != std::string::npos);
}

TEST_CASE("photo: Sync Settings waits for a slider drag", "[photo_controller][threaded]")
{
  HeadlessApp r;
  openFolderSelectAll(r);
  r.ctl().ui.clearStatus();
  r.state().editor.chain.dragging = true;
  r.ctl().photo.syncSettings();
  CHECK(r.status().empty());
  CHECK_FALSE(r.app.workers.sync.outstanding());
  r.state().editor.chain.dragging = false;
}

// ---- Snapshots

TEST_CASE("photo: snapshots are added, numbered, selected and deleted, and none of it is an undo step",
          "[photo_controller]")
{
  HeadlessApp r;
  r.ctl().photo.addSnapshot(); // no picture: nothing
  CHECK(ed(r).photo.snapshots.empty());

  REQUIRE(r.openNow(r.placePng("a.png", 64, 48)));
  const size_t steps = ed(r).adjust.historySize();

  r.ctl().photo.addSnapshot();
  r.ctl().photo.addSnapshot();
  r.ctl().photo.addSnapshot();
  REQUIRE(ed(r).photo.snapshots.size() == 3);
  CHECK(ed(r).photo.snapshots[0].name == "Snapshot 1");
  CHECK(ed(r).photo.snapshots[2].name == "Snapshot 3");
  CHECK(r.status() == "Saved snapshot: Snapshot 3");
  CHECK_FALSE(r.statusIsError());
  CHECK(r.state().ui.snapshots.sel == 2); // the new one is selected
  CHECK(ed(r).sidecar.snapshotsDirty);
  CHECK(ed(r).adjust.historySize() == steps);

  r.state().ui.snapshots.sel = 1;
  r.ctl().photo.deleteSelectedSnapshot();
  REQUIRE(ed(r).photo.snapshots.size() == 2);
  CHECK(ed(r).photo.snapshots[0].name == "Snapshot 1");
  CHECK(ed(r).photo.snapshots[1].name == "Snapshot 3");
  CHECK(r.status() == "Deleted snapshot: Snapshot 2");
  CHECK(r.state().ui.snapshots.sel == -1);
  CHECK(ed(r).adjust.historySize() == steps);

  r.ctl().photo.deleteSelectedSnapshot(); // nothing selected: nothing happens
  CHECK(ed(r).photo.snapshots.size() == 2);

  r.ctl().photo.addSnapshot(); // the first unused number comes back
  CHECK(ed(r).photo.snapshots.back().name == "Snapshot 2");
}

TEST_CASE("photo: a picture holds at most kMaxSnapshots snapshots", "[photo_controller]")
{
  HeadlessApp r;
  REQUIRE(r.openNow(r.placePng("a.png", 32, 32)));
  for (size_t i = 0; i < kMaxSnapshots; ++i)
    r.ctl().photo.addSnapshot();
  REQUIRE(ed(r).photo.snapshots.size() == kMaxSnapshots);

  r.ctl().photo.addSnapshot();
  CHECK(ed(r).photo.snapshots.size() == kMaxSnapshots);
  CHECK(r.statusIsError());
  CHECK(r.status() == "A picture holds at most " + std::to_string(kMaxSnapshots) + " snapshots: delete one first");
}

TEST_CASE("photo: restoring a snapshot IS an edit: one undo step", "[photo_controller]")
{
  HeadlessApp r;
  REQUIRE(r.openNow(r.placePng("a.png", 64, 48)));
  r.ctl().editor.setAdjustment(AdjId::Exposure, 0.5f);
  r.ctl().editor.adjustChanged();
  REQUIRE(r.settle());
  r.ctl().photo.addSnapshot(); // "Snapshot 1" = exposure 0.5

  r.ctl().editor.setAdjustment(AdjId::Exposure, 1.5f);
  r.ctl().editor.adjustChanged();
  REQUIRE(r.settle());
  const size_t steps = ed(r).adjust.historySize();

  r.ctl().editor.applySnapshotEntry(0);
  CHECK(ed(r).adjust.get(AdjId::Exposure) == Approx(0.5f).margin(1e-4));
  CHECK(ed(r).adjust.historySize() == steps + 1);
  CHECK(r.status() == "Restored snapshot: Snapshot 1");
  CHECK(r.state().ui.snapshots.sel == 0);

  r.ctl().editor.applySnapshotEntry(0); // it already looks like that
  CHECK(r.status() == "Already looks like \"Snapshot 1\"");
  CHECK(ed(r).adjust.historySize() == steps + 1);

  r.ctl().editor.applySnapshotEntry(99); // out of range: nothing
  CHECK(ed(r).adjust.historySize() == steps + 1);
  REQUIRE(r.settle());
}

// ---- Info about the file

TEST_CASE("photo: the camera data and the colour tag are read once per opened picture", "[photo_controller]")
{
  HeadlessApp r;
  REQUIRE(r.openNow(r.placePng("a.png", 40, 30)));
  EditorState &e = r.state().editor;

  // The camera data is read when the Info pane first asks...
  CHECK(e.photo.infoSerial != e.imageSerial);
  CHECK(r.ctl().photo.currentPhotoInfo().empty()); // a PNG made in memory has no camera data
  CHECK(e.photo.infoSerial == e.imageSerial);

  // ...but the colour tag is already read: opening a picture announces it.
  CHECK(e.photo.colorTagSerial == e.imageSerial);
  const color_tag::ColorTag &tag = r.ctl().photo.currentColorTag();
  CHECK_FALSE(tag.text.empty()); // every readable file says something: sRGB, untagged, ...
  const std::string text = tag.text;

  const uint64_t first = e.imageSerial;
  REQUIRE(r.openNow(r.placePng("b.png", 20, 20)));
  CHECK(e.imageSerial != first);
  CHECK(e.photo.infoSerial != e.imageSerial); // the next picture's camera data waits for the pane
  CHECK(e.photo.colorTagSerial == e.imageSerial);
  CHECK(r.ctl().photo.currentColorTag().text == text);
}

TEST_CASE("photo: the colour notice names what the file says, for every file", "[photo_controller]")
{
  HeadlessApp r;
  REQUIRE(r.openNow(r.placePng("a.png", 40, 30)));
  const color_tag::ColorTag tag = r.ctl().photo.currentColorTag();
  REQUIRE_FALSE(tag.text.empty());

  r.ctl().ui.clearStatus();
  r.ctl().photo.announceColorTag();
  CHECK_FALSE(r.statusIsError());
  const std::string want =
      "Color: " + tag.text + (tag.srgb ? std::string() : std::string(". Shown as sRGB, not converted"));
  CHECK(r.status() == want);
}
} // namespace photo_cases
