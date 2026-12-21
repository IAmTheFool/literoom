// cases/dialogs.inc - included from literoom_test.cpp: no main(), no check.hpp, no
// #define LITEUI_IMPLEMENTATION. Helpers and TEST_CASEs live in namespace dialogs_cases.
//
// The controllers ask a `Dialogs` (app/platform/dialogs.hpp) instead of calling LiteUI's
// native pickers, so File > Open Folder, Open, Export and Import LUTs can run here with no
// window and nobody to click. These cases hand an App a scripted Dialogs and check what
// the controllers ask for and what they do with the answer (a cancel, a picked folder).

#include "app/app.hpp"
#include "app/platform/dialogs.hpp"
#include "app_fixture.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace dialogs_cases
{
// The scripted Dialogs and the Rig (an App that owns one) are shared with the
// controller tests: see tests/app_fixture.hpp.
using fixture::ScriptedDialogs;
using Rig = fixture::HeadlessApp;

TEST_CASE("dialogs: Open Folder asks once and a cancel changes nothing", "[dialogs]")
{
  Rig r; // openFolderAnswer is empty: the user cancels
  r.app.controller.library.openFolder();
  REQUIRE(r.dlg->titles.size() == 1);
  CHECK(r.dlg->titles[0] == "Open Folder");
  CHECK_FALSE(r.app.controller.library.hasPictures());
}

TEST_CASE("dialogs: Open Folder on a folder with no pictures says so", "[dialogs]")
{
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / "literoom_dialogs_empty_folder";
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir);

  Rig r;
  r.dlg->openFolderAnswer = dir.string();
  r.app.controller.library.openFolder();
  CHECK_FALSE(r.app.controller.library.hasPictures());
  CHECK(r.app.state.ui.statusIsError);
  CHECK(r.app.state.ui.statusMsg.find("No " + image_formats::readableFormatsText() + " pictures in") == 0);

  fs::remove_all(dir, ec);
}

TEST_CASE("dialogs: Open with only non-pictures picked says so", "[dialogs]")
{
  Rig r;
  r.dlg->openFilesAnswer = {"/x/a.txt", "/x/b.cube"}; // the dialog also offers All Files
  r.app.controller.library.openImages();
  REQUIRE(r.dlg->titles.size() == 1);
  CHECK(r.dlg->titles[0] == "Open Images");
  CHECK_FALSE(r.app.controller.library.hasPictures());
  CHECK(r.app.state.ui.statusIsError);
  CHECK(r.app.state.ui.statusMsg == "No " + image_formats::readableFormatsText() + " pictures selected");
}

TEST_CASE("dialogs: a batch export with nothing picked does not open a dialog", "[dialogs]")
{
  Rig r;
  r.app.controller.exporter.exportSelected();
  CHECK(r.dlg->titles.empty()); // refused before any dialog
  CHECK(r.app.state.ui.statusIsError);
}

TEST_CASE("dialogs: a batch export asks for a folder and a cancel starts nothing", "[dialogs]")
{
  Rig r;
  r.app.controller.exporter.startExportBatch({"/x/a.jpg"});
  REQUIRE(r.dlg->titles.size() == 1);
  CHECK(r.dlg->titles[0] == "Export to Folder");
  CHECK_FALSE(r.app.workers.exporter.busy());
}

TEST_CASE("dialogs: Import LUTs asks for files and a cancel imports nothing", "[dialogs]")
{
  Rig r;
  r.app.controller.look.importLuts();
  REQUIRE(r.dlg->titles.size() == 1);
  CHECK(r.dlg->titles[0] == "Import LUTs");
}

TEST_CASE("dialogs: CancelDialogs and a null Dialogs give a working App", "[dialogs]")
{
  App cancelling(std::make_unique<CancelDialogs>());
  cancelling.controller.library.openFolder(); // cancelled: no window, no hang
  CHECK_FALSE(cancelling.controller.library.hasPictures());

  App fallback(nullptr); // read as "the real pickers": built, never asked
  CHECK(fallback.dialogs != nullptr);
}
} // namespace dialogs_cases
