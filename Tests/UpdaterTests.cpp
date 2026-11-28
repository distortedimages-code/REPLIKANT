// Tests for the update checker's offline parts: version compare, GitHub answer parsing,
// checksum file, and the in-place replacement of installed bundles (same design as OXIde).

#include <cerrno>
#include <JuceHeader.h>

#include "../Source/plugin/Updater.h"

static int failures = 0, checks = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        ++checks;                                                                   \
        if (! (cond)) { ++failures; std::printf ("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } \
    } while (0)

static const juce::String kComp = "REPLIK8.component", kVst = "REPLIK8.vst3", kApp = "REPLIK8.app";
static const juce::String kOldComp = "REPLIKANT.component", kOldVst = "REPLIKANT.vst3";

static void testVersions()
{
    CHECK (Updater::isNewer ("v0.3.0", "0.2.0"));
    CHECK (Updater::isNewer ("0.2.1", "0.2.0"));
    CHECK (Updater::isNewer ("1.0", "0.9.9"));
    CHECK (Updater::isNewer ("v0.10.0", "0.9.0"));      // numeric, not alphabetical
    CHECK (! Updater::isNewer ("0.2.0", "0.2.0"));
    CHECK (! Updater::isNewer ("v0.1.9", "0.2.0"));
    CHECK (! Updater::isNewer ("0.2.0-beta", "0.2.0"));
    CHECK (! Updater::isNewer ("garbage", "0.2.0"));
}

static juce::String releaseJson (const juce::String& tag, bool draft, bool prerelease, bool withSha)
{
    juce::String assets;
    for (const juce::String name : { "REPLIKANT-mac.dmg", "REPLIKANT-mac.zip" })
    {
        assets << (assets.isEmpty() ? "" : ", ") << "{ \"name\": \"" << name << "\", \"browser_download_url\": \"https://github.com/o/r/releases/download/" << tag << "/" << name << "\" }";
        if (withSha)
            assets << ", { \"name\": \"" << name << ".sha256\", \"browser_download_url\": \"https://github.com/o/r/releases/download/" << tag << "/" << name << ".sha256\" }";
    }
    return "{ \"tag_name\": \"" + tag + "\", \"name\": \"Big update\", \"draft\": " + juce::String (draft ? "true" : "false")
         + ", \"prerelease\": " + juce::String (prerelease ? "true" : "false")
         + ", \"html_url\": \"https://github.com/o/r/releases/tag/" + tag + "\", "
           "\"body\": \"- Plug-in\\r\\n- Updates\", \"assets\": [ " + assets + " ] }";
}

static void testParsing()
{
    auto r = Updater::parseLatestRelease (releaseJson ("v0.3.0", false, false, true), Updater::assetName);
    CHECK (r.has_value());
    if (r)
    {
        CHECK (r->version == "0.3.0");
        CHECK (r->title == "Big update");
        CHECK (r->notes == "- Plug-in\n- Updates");
        CHECK (r->zipUrl.endsWith ("/REPLIKANT-mac.zip"));
        CHECK (r->shaUrl.endsWith ("/REPLIKANT-mac.zip.sha256"));
        CHECK (r->pageUrl.startsWith ("https://github.com/"));
    }
    CHECK (! Updater::parseLatestRelease (releaseJson ("v0.3.0", true, false, true), Updater::assetName).has_value());   // draft
    CHECK (! Updater::parseLatestRelease (releaseJson ("v0.3.0", false, true, true), Updater::assetName).has_value());   // pre-release
    auto noSha = Updater::parseLatestRelease (releaseJson ("v0.3.0", false, false, false), Updater::assetName);
    CHECK (noSha.has_value() && noSha->shaUrl.isEmpty());                                                                 // install refuses later
    CHECK (! Updater::parseLatestRelease ("not json", Updater::assetName).has_value());
    CHECK (! Updater::parseLatestRelease ("{ \"message\": \"Not Found\" }", Updater::assetName).has_value());

    const juce::String hex = "3a7bd3e2360a3d29eea436fcfb7e44c735d117c42d1c1835420b6b9942dd4f1b";
    CHECK (Updater::expectedSha (hex + "  REPLIKANT-mac.zip\n") == hex);
    CHECK (Updater::expectedSha (hex.toUpperCase()) == hex);
    CHECK (Updater::expectedSha ("nope") == "");
}

// The list GitHub gives (newest first, but not trusted to be), and what each version brings, in short.
static void testNews()
{
    const auto list = "[ " + releaseJson ("v0.5.9", false, false, true) + ", " + releaseJson ("v0.5.11", false, false, true) + ", "
                    + releaseJson ("v0.5.12", false, true, true) + ", " + releaseJson ("v0.5.10", false, false, true) + " ]";
    const auto all = Updater::parseReleases (list, Updater::assetName);
    CHECK (all.size() == 3);                                   // the pre-release left out
    if (all.size() == 3)
        CHECK (all[0].version == "0.5.11" && all[1].version == "0.5.10" && all[2].version == "0.5.9");
    CHECK (Updater::parseReleases ("{ \"message\": \"rate limit\" }", Updater::assetName).empty());

    const auto notes = juce::String::fromUTF8 (
        "**REPLIK8 0.5.10** : la mesure guidée ne bloque plus sur un faux changement de volume.\n\n"
        "- **Plus de pause « Le son a changé de volume »** quand personne n'a touché la machine. À la fin...\n"
        "- **Chaque partie commence dans le silence** : un long relâchement...\n"
        "- Tout ce qu'apportait la 0.5.9 reste : le simulateur réglé sur une vraie machine.\n\n"
        "Pour garder un kit sur la machine, toujours **Shift + Store**.\n");
    const auto n = Updater::summarise ("0.5.10", notes);
    CHECK (n.version == "0.5.10");
    CHECK (n.headline == juce::String::fromUTF8 ("La mesure guidée ne bloque plus sur un faux changement de volume"));
    CHECK (n.points.size() == 3);
    if (n.points.size() == 3)
    {
        CHECK (n.points[0] == juce::String::fromUTF8 ("Plus de pause « Le son a changé de volume »"));
        CHECK (n.points[1] == "Chaque partie commence dans le silence");
        CHECK (n.points[2] == juce::String::fromUTF8 ("Tout ce qu'apportait la 0.5.9 reste"));
    }
    // notes that aren't written that way still give something short
    const auto plain = Updater::summarise ("0.3.0", "Fixes.\n- Plug-in\n- Updates");
    CHECK (plain.headline == "Fixes" && plain.points.size() == 2);
}

// A fake installed bundle and a fake release zip.
static void makeBundle (const juce::File& bundle, const juce::String& version, const juce::String& payload)
{
    bundle.getChildFile ("Contents/MacOS").createDirectory();
    bundle.getChildFile ("Contents/Info.plist").replaceWithText (
        "<plist><dict><key>CFBundleIdentifier</key><string>" + juce::String (Updater::bundleId) + "</string>"
        "<key>CFBundleShortVersionString</key><string>" + version + "</string></dict></plist>");
    bundle.getChildFile ("Contents/MacOS/REPLIKANT").replaceWithText (payload);
}

static juce::String payloadOf (const juce::File& bundle)
{
    return bundle.getChildFile ("Contents/MacOS/REPLIKANT").loadFileAsString();
}

static juce::File makeZip (const juce::File& dir, const juce::String& version, juce::StringArray bundleNames)
{
    const auto src = dir.getChildFile ("zip-src");
    src.deleteRecursively();
    juce::ZipFile::Builder builder;
    for (const auto& name : bundleNames)
    {
        makeBundle (src.getChildFile (name), version, "new " + version);
        for (const auto& f : src.getChildFile (name).findChildFiles (juce::File::findFiles, true))
            builder.addFile (f, 9, f.getRelativePathFrom (src).replaceCharacter ('\\', '/'));
    }
    const auto zip = dir.getChildFile ("release.zip");
    zip.deleteFile();
    juce::FileOutputStream os (zip);
    builder.writeToStream (os, nullptr);
    return zip;
}

static bool unzip (const juce::File& zip, const juce::File& dest)
{
    juce::ZipFile z (zip);
    return z.getNumEntries() > 0 && z.uncompressTo (dest).wasOk();
}

static void testInstall()
{
    const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("replikant-updater-test");
    dir.deleteRecursively();
    const auto components = dir.getChildFile ("Components"), vst3 = dir.getChildFile ("VST3");
    const auto au = components.getChildFile (kComp), vst = vst3.getChildFile (kVst);
    makeBundle (au, "0.2.0", "old");
    makeBundle (vst, "0.2.0", "old");

    // the normal case: both replaced, nothing left behind
    auto zip = makeZip (dir, "0.3.0", { kComp, kVst, kApp });
    juce::StringArray installed;
    auto r = Updater::installBundles (zip, { au, vst }, "v0.3.0", unzip, installed);
    CHECK (r.wasOk());
    CHECK (installed.size() == 2);
    CHECK (payloadOf (au) == "new 0.3.0");
    CHECK (vst.getChildFile ("Contents/Info.plist").loadFileAsString().contains ("0.3.0"));
    CHECK (components.findChildFiles (juce::File::findFilesAndDirectories, false, "*").size() == 1);   // no staging or .old left

    // a zip with the wrong version is refused and the installed bundle is kept
    zip = makeZip (dir, "0.2.5", { kComp });
    installed.clear();
    r = Updater::installBundles (zip, { au }, "0.4.0", unzip, installed);
    CHECK (r.failed() && installed.isEmpty());
    CHECK (payloadOf (au) == "new 0.3.0");

    // a format missing from the release: that one is left alone, the others are updated
    zip = makeZip (dir, "0.4.0", { kComp });
    installed.clear();
    r = Updater::installBundles (zip, { au, vst }, "0.4.0", unzip, installed);
    CHECK (r.failed() && installed.size() == 1);
    CHECK (payloadOf (au) == "new 0.4.0");
    CHECK (payloadOf (vst) == "new 0.3.0");

    // an unreadable download changes nothing
    const auto bad = dir.getChildFile ("bad.zip");
    bad.replaceWithText ("this is not a zip");
    installed.clear();
    r = Updater::installBundles (bad, { au }, "0.5.0", unzip, installed);
    CHECK (r.failed() && installed.isEmpty());
    CHECK (payloadOf (au) == "new 0.4.0");
    CHECK (components.findChildFiles (juce::File::findFilesAndDirectories, false, "*").size() == 1);

    dir.deleteRecursively();
}

// A folder the plug-in can't write in (installed from the disk image into /Library): the bundle
// is checked in a temporary folder, then swapped by one script run as administrator.
static void testElevated()
{
    const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("replikant-updater-elevated");
    const auto components = dir.getChildFile ("Components"), vst3 = dir.getChildFile ("VST3");
    const auto au = components.getChildFile (kComp), vst = vst3.getChildFile (kVst);
    const auto protectedFolder = [components] (const juce::File& f) { return f != components; };
    const auto shell = [] (const juce::String& script)
    {
        juce::ChildProcess p;
        return p.start (juce::StringArray { "/bin/sh", "-c", script }) && p.waitForProcessToFinish (20000) && p.getExitCode() == 0;
    };
    const auto reset = [&]
    {
        dir.deleteRecursively();
        makeBundle (au, "0.3.0", "old");
        makeBundle (vst, "0.3.0", "old");
        return makeZip (dir, "0.3.1", { kComp, kVst, kApp });
    };
    const auto entries = [] (const juce::File& f) { return f.findChildFiles (juce::File::findFilesAndDirectories, false, "*", juce::File::FollowSymlinks::no).size(); };

    // the password given: one script for the protected folder, the other folder done directly
   #if ! JUCE_WINDOWS
    {
        const auto zip = reset();
        int runs = 0;
        juce::String ran;
        juce::StringArray installed;
        const auto r = Updater::installBundles (zip, { au, vst }, "0.3.1", unzip, installed,
                                                [&] (const juce::String& script) { ++runs; ran = script; return shell (script); }, protectedFolder);
        CHECK (r.wasOk());
        CHECK (runs == 1);
        CHECK (installed.size() == 2);
        CHECK (payloadOf (au) == "new 0.3.1");
        CHECK (payloadOf (vst) == "new 0.3.1");
        CHECK (entries (components) == 1 && entries (vst3) == 1);   // nothing left behind
        CHECK (ran.contains ("/Components/REPLIK8.component") && ! ran.contains ("VST3"));
    }
   #endif

    // the password refused: the protected bundle stays as it was, the rest is installed
    {
        const auto zip = reset();
        juce::StringArray installed;
        const auto r = Updater::installBundles (zip, { au, vst }, "0.3.1", unzip, installed,
                                                [] (const juce::String&) { return false; }, protectedFolder);
        CHECK (r.failed() && r.getErrorMessage().contains ("REPLIK8.component"));
        CHECK (installed.size() == 1);
        CHECK (payloadOf (au) == "old");
        CHECK (entries (components) == 1);
    }

    // no way to ask: reported, left as it was
    {
        const auto zip = reset();
        juce::StringArray installed;
        const auto r = Updater::installBundles (zip, { au, vst }, "0.3.1", unzip, installed, {}, protectedFolder);
        CHECK (r.failed() && installed.size() == 1);
        CHECK (payloadOf (au) == "old");
    }

    // installed under its old name (until 0.3.0): REPLIK8's bundle takes its place, the old one goes, in a folder
    // it can write in and in a protected one
   #if ! JUCE_WINDOWS
    {
        dir.deleteRecursively();
        const auto oldAu = components.getChildFile (kOldComp), oldVst = vst3.getChildFile (kOldVst);
        makeBundle (oldAu, "0.3.0", "old");
        makeBundle (oldVst, "0.3.0", "old");
        const auto zip = makeZip (dir, "0.3.1", { kComp, kVst, kApp, kOldComp, kOldVst });
        juce::StringArray installed;
        const auto r = Updater::installBundles (zip, { oldAu, oldVst }, "0.3.1", unzip, installed, shell, protectedFolder);
        CHECK (r.wasOk());
        CHECK (installed.size() == 2);
        CHECK (payloadOf (components.getChildFile (kComp)) == "new 0.3.1" && payloadOf (vst3.getChildFile (kVst)) == "new 0.3.1");
        CHECK (! oldAu.exists() && ! oldVst.exists());
        CHECK (entries (components) == 1 && entries (vst3) == 1);
    }
   #endif

    // paths with spaces and quotes survive the shell
    CHECK (Updater::shellQuote ("/a b/it's") == "'/a b/it'\\''s'");
    dir.deleteRecursively();
}

// (0.4.26) A folder the plug-in can write in, but macOS refuses to let it move the old bundle aside (an app it
// protects, a bundle of another account): the administrator step tries; refused there too, nothing is lost and the
// message says why and what to do, without blaming the app for being open.
static void testRefusedSwap()
{
    const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("replikant-updater-refused");
    const auto apps = dir.getChildFile ("Applications");
    const auto app = apps.getChildFile (kApp);
    const auto refuse = [app] (const juce::File& from, const juce::File& to) -> int
    {
        if (from == app)
            return EPERM;
        return from.moveFileTo (to) ? 0 : EACCES;
    };
    const auto reset = [&]
    {
        dir.deleteRecursively();
        makeBundle (app, "0.4.25", "old");
        return makeZip (dir, "0.4.26", { kComp, kVst, kApp });
    };
    const auto entries = [] (const juce::File& f) { return f.findChildFiles (juce::File::findFilesAndDirectories, false, "*", juce::File::FollowSymlinks::no).size(); };

    // no way to ask: said plainly, left as it was, nothing left behind
    {
        const auto zip = reset();
        juce::StringArray installed;
        const auto r = Updater::installBundles (zip, { app }, "0.4.26", unzip, installed, {}, {}, refuse);
        CHECK (r.failed() && r.getErrorMessage().contains ("protection des applis"));
        CHECK (! r.getErrorMessage().contains ("en cours d'utilisation"));
        CHECK (installed.isEmpty() && payloadOf (app) == "old" && entries (apps) == 1);
    }

   #if ! JUCE_WINDOWS
    // the administrator step does the swap
    {
        const auto zip = reset();
        int runs = 0;
        juce::StringArray installed;
        const auto r = Updater::installBundles (zip, { app }, "0.4.26", unzip, installed,
                                                [&] (const juce::String& script)
                                                {
                                                    ++runs;
                                                    juce::ChildProcess p;
                                                    return p.start (juce::StringArray { "/bin/sh", "-c", script }) && p.waitForProcessToFinish (20000)
                                                           && p.getExitCode() == 0;
                                                }, {}, refuse);
        CHECK (r.wasOk() && runs == 1 && installed.size() == 1);
        CHECK (payloadOf (app) == "new 0.4.26");
        CHECK (entries (apps) == 1);
    }

    // refused there too (the script runs, the bundle doesn't move): left as it was, the way out given
    {
        const auto zip = reset();
        juce::StringArray installed;
        const auto r = Updater::installBundles (zip, { app }, "0.4.26", unzip, installed,
                                                [] (const juce::String&) { return true; }, {}, refuse);
        CHECK (r.failed() && r.getErrorMessage().contains ("DMG"));
        CHECK (installed.isEmpty() && payloadOf (app) == "old" && entries (apps) == 1);
    }
   #endif
    dir.deleteRecursively();
}

int main()
{
    juce::ScopedJuceInitialiser_GUI init;
    testVersions();
    testParsing();
    testNews();
    testInstall();
    testElevated();
    testRefusedSwap();
    std::printf ("%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
