// cases/sidecar_process.inc: the process version ("process" in the sidecar wrapper,
// kProcessPv1 / kProcessMax in io/sidecar.hpp). It pins the promise
// for: a file made before the key existed is PV1, and PV1 files keep their exact bytes.

namespace sidecar_process_cases
{
static std::string fileAt(int process)
{
  return sidecarFileText("p.jpg", 100, 80, sidecarEditsToJson(SidecarEdits{}), PhotoMeta{}, SnapshotList{},
                         color::Assign::None, process);
}
static SidecarCheck check(const std::string &text, SidecarHead *head)
{
  return sidecarCheckText(text, 100, 80, head);
}
// `text` with one more top-level key right after the opening brace.
static std::string withKey(std::string text, const std::string &keyAndValue)
{
  text.insert(1, keyAndValue + ",");
  return text;
}

TEST_CASE("sidecar_process: aFileWithNoKeyIsPv1", "[sidecar_process]")
{
  // The oldest kind of file: exactly what a build from before the key wrote.
  const std::string old =
      R"({"app":"literoom","version":1,"image":{"name":"p.jpg","width":100,"height":80},"edits":{}})";
  SidecarHead head;
  CHECK(check(old, &head) == SidecarCheck::Ok);
  CHECK(head.process == kProcessPv1);
}

TEST_CASE("sidecar_process: pv1IsNeverWritten", "[sidecar_process]")
{
  // Asking for PV1 explicitly writes the same bytes as not asking at all, and no key.
  const std::string plain =
      sidecarFileText("p.jpg", 100, 80, sidecarEditsToJson(SidecarEdits{}), PhotoMeta{});
  CHECK(fileAt(kProcessPv1) == plain);
  CHECK(plain.find("\"process\"") == std::string::npos);
}

TEST_CASE("sidecar_process: anExplicitPv1IsAccepted", "[sidecar_process]")
{
  SidecarHead head;
  CHECK(check(withKey(fileAt(kProcessPv1), "\"process\":1"), &head) == SidecarCheck::Ok);
  CHECK(head.process == kProcessPv1);
}

TEST_CASE("sidecar_process: aProcessThisBuildCannotRenderIsRefusedAsNewer", "[sidecar_process]")
{
  // The key goes right after "version", and a build that does not know the process
  // ignores the whole file instead of rendering its edits with the wrong pipeline.
  const std::string future = fileAt(kProcessMax + 1);
  const size_t pv = future.find("\"version\""), pp = future.find("\"process\""),
               pi = future.find("\"image\"");
  CHECK((pv != std::string::npos && pp != std::string::npos && pi != std::string::npos));
  CHECK((pv < pp && pp < pi));
  SidecarHead head;
  CHECK(check(future, &head) == SidecarCheck::Newer);

  // Every reader goes through the check, so the rewriters refuse it too and leave
  // the file alone (a rewrite would otherwise lose the process).
  std::string out, err;
  const SidecarEdits look;
  CHECK_FALSE(sidecarSyncLook(future, "p.jpg", 100, 80, look.values, look.curves, look.mix, look.grade,
                              look.lut, look.parametric, look.points, &out, &err));
  CHECK(err.find("newer Literoom") != std::string::npos);
  MetaPatch patch;
  patch.rating = 3;
  PhotoMeta after;
  CHECK_FALSE(sidecarPatchMeta(future, "p.jpg", 100, 80, patch, &out, &after, &err));
  CHECK_FALSE(sidecarPatchColor(future, "p.jpg", 100, 80, color::Assign::Srgb, &out, &err));
}

TEST_CASE("sidecar_process: aProcessThatIsNotAWholeNumberFromOneIsUnreadable", "[sidecar_process]")
{
  // Guessing a pipeline for a damaged value could render the wrong picture, so
  // each of these is refused with a reason the status line can show.
  for (const char *value : {"\"process\":\"1\"", "\"process\":1.5", "\"process\":0", "\"process\":-1",
                            "\"process\":null", "\"process\":true", "\"process\":[1]"})
  {
    INFO(value);
    SidecarHead head;
    CHECK(check(withKey(fileAt(kProcessPv1), value), &head) == SidecarCheck::Unparsable);
    CHECK_FALSE(head.parseError.empty());
  }
}

TEST_CASE("sidecar_process: rewritesKeepTheFileExactlyAsItWas", "[sidecar_process]")
{
  // A PV1 picture stays a PV1 file through Sync Settings, batch rating and the
  // Interpret-as patch: still no key, and still readable.
  const std::string old = fileAt(kProcessPv1);
  std::string out, err;
  const SidecarEdits look;
  SidecarHead head;

  REQUIRE(sidecarSyncLook(old, "p.jpg", 100, 80, look.values, look.curves, look.mix, look.grade, look.lut, look.parametric, look.points,
                          &out, &err));
  CHECK(out == old);
  CHECK(check(out, &head) == SidecarCheck::Ok);

  MetaPatch patch;
  patch.rating = 4;
  PhotoMeta after;
  REQUIRE(sidecarPatchMeta(old, "p.jpg", 100, 80, patch, &out, &after, &err));
  CHECK(out.find("\"process\"") == std::string::npos);
  CHECK(check(out, &head) == SidecarCheck::Ok);

  REQUIRE(sidecarPatchColor(old, "p.jpg", 100, 80, color::Assign::DisplayP3, &out, &err));
  CHECK(out.find("\"process\"") == std::string::npos);
  CHECK(check(out, &head) == SidecarCheck::Ok);

  // And the reader reports PV1 for such a file (and for no file at all).
  SidecarEdits e;
  PhotoMeta meta;
  SnapshotList snaps;
  int W = 0, H = 0, process = 99;
  REQUIRE(sidecarReadForRewrite(old, 100, 80, &e, &meta, &snaps, &W, &H, &err, nullptr, &process));
  CHECK(process == kProcessPv1);
  process = 99;
  REQUIRE(sidecarReadForRewrite("", 100, 80, &e, &meta, &snaps, &W, &H, &err, nullptr, &process));
  CHECK(process == kProcessPv1);
}
} // namespace sidecar_process_cases
