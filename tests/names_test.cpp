// Tests for the parts of Manga Reader that don't need the game: book names, file names, page order, spreads, CBZ
// reading and the library scan. Build and run on any PC (see tests/run.sh).

#include "Archive.h"
#include "Library.h"
#include "Names.h"
#include "Spreads.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

namespace fs = std::filesystem;
using namespace mr;

static int g_fail = 0;
#define CHECK(x)                                                         \
	do {                                                                 \
		if (!(x)) {                                                      \
			std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #x);     \
			++g_fail;                                                    \
		}                                                                \
	} while (0)

static void Book(const char* a_name, const char* a_series, int a_vol)
{
	const auto b = names::ParseBookName(a_name);
	if (!a_series) {
		CHECK(!b);
		if (b) {
			std::printf("     \"%s\" parsed as \"%s\" %d\n", a_name, b->series.c_str(), b->volume);
		}
		return;
	}
	CHECK(b && b->series == a_series && b->volume == a_vol);
	if (!b || b->series != a_series || b->volume != a_vol) {
		std::printf("     \"%s\" -> %s %d\n", a_name, b ? b->series.c_str() : "(none)", b ? b->volume : 0);
	}
}

static void Vol(const char* a_stem, const char* a_series, int a_vol)
{
	const auto v = names::VolumeFromFileName(a_stem, a_series);
	CHECK(a_vol ? (v && *v == a_vol) : !v);
	if (a_vol ? !(v && *v == a_vol) : static_cast<bool>(v)) {
		std::printf("     \"%s\" -> %d (want %d)\n", a_stem, v ? *v : 0, a_vol);
	}
}

int main(int argc, char** argv)
{
	// ---- book names (Manga Collector's, and item sorters' tags)
	Book("Frieren Beyond Journey's End Vol. 01", "Frieren Beyond Journey's End", 1);
	Book("A Sign of Affection Vol. 11", "A Sign of Affection", 11);
	Book("Dragonball Z Vol. 26", "Dragonball Z", 26);
	Book("[Book] Overlord Vol. 19", "Overlord", 19);
	Book("(Misc) Food Wars Vol. 36", "Food Wars", 36);
	Book("{Manga} Tomo-chan is a girl! Vol. 08", "Tomo-chan is a girl!", 8);
	Book("Studio Apartment, Good Lighting, Angel Included Vol. 07", "Studio Apartment, Good Lighting, Angel Included", 7);
	Book("The 100 Girlfriends Who Really Really Love You Vol. 18", "The 100 Girlfriends Who Really Really Love You", 18);
	Book("Chillin in Another World with Level 2 Super Cheat Powers Vol. 12", "Chillin in Another World with Level 2 Super Cheat Powers", 12);
	Book("Some Series Volume 3", "Some Series", 3);
	Book("Hokkaido Gals Are Super Adorable Vol. 1-2", "Hokkaido Gals Are Super Adorable", 1);  // two in one: the first
	Book("Hokkaido Gals Are Super Adorable Vol. 3-4", "Hokkaido Gals Are Super Adorable", 3);
	{
		const auto h = names::ParseBookName("Hokkaido Gals Are Super Adorable Vol. 3-4");
		CHECK(h && h->volumeTo == 4 && h->label == "3-4");
		const auto f = names::ParseBookName("Frieren Beyond Journey's End Vol. 01");
		CHECK(f && f->volumeTo == 0 && f->label == "01");
	}
	Book("Some Series v4", "Some Series", 4);
	Book("Grognak the Barbarian", nullptr, 0);
	Book("Astoundingly Awesome Tales #5", nullptr, 0);
	Book("Vol. 3", nullptr, 0);
	Book("Revolver", nullptr, 0);  // "v" inside a word isn't a volume

	// ---- series keys
	CHECK(names::Key("Frieren: Beyond Journey's End") == names::Key("FrierenBeyondJourneysEnd"));
	CHECK(names::Key("Dragon Ball Z") == names::Key("Dragonball Z"));
	CHECK(names::Key("Tomo-chan Is a Girl!") == names::Key("tomochan is a girl"));
	CHECK(names::Key("Frieren Beyond Journey's End [Digital] (2021)") == names::Key("Frieren Beyond Journey's End"));
	CHECK(names::Key("Overlord (Light Novel)") == names::Key("Overlord"));

	// ---- file names
	Vol("Vol 01", "Frieren", 1);
	Vol("Vol. 12", "", 12);
	Vol("Frieren v03", "Frieren", 3);
	Vol("Frieren - Volume 7 (2021) (Digital)", "Frieren", 7);
	Vol("07", "", 7);
	Vol("07 - Title (2019)", "", 7);
	Vol("The 100 Girlfriends Who Really Really Love You v05", "The 100 Girlfriends Who Really Really Love You", 5);
	Vol("The 100 Girlfriends Who Really Really Love You 05", "The 100 Girlfriends Who Really Really Love You", 5);
	Vol("Chillin in Another World with Level 2 Super Cheat Powers 04", "Chillin in Another World with Level 2 Super Cheat Powers", 4);
	Vol("Overlord 2 v05", "Overlord 2", 5);
	Vol("Cover", "", 0);
	Vol("Dragon Ball Z c001-010 v1", "Dragon Ball Z", 1);
	// whatever else is in the name, "v01" / "vol. 1" / "vol 1" decides
	Vol("[1r0n] Frieren - Beyond Journey's End v01 (2021) (Digital) (1r0n)", "Frieren Beyond Journey's End", 1);
	Vol("Frieren Vol. 1", "", 1);
	Vol("Vol. 1-2", "Hokkaido Gals Are Super Adorable", 1);
	Vol("Hokkaido Gals Are Super Adorable Vol. 3-4", "Hokkaido Gals Are Super Adorable", 3);
	Vol("Hokkaido Gals v03-04 (Digital)", "Hokkaido Gals Are Super Adorable", 3);
	Vol("Frieren vol 1", "", 1);
	Vol("Frieren_v01", "", 1);
	Vol("frieren-vol.12-final", "", 12);
	Vol("Some Random Name v07 [v2]", "", 7);
	Vol("Scans (v03)", "", 3);
	Vol("100 Girlfriends 05", "The 100 Girlfriends Who Really Really Love You", 5);
	Vol("Volume 01 - Chapters 1-9", "", 1);
	Vol("Rev2 Edition", "", 2);  // no volume word: the plain number

	// ---- page order
	CHECK(names::NaturalLess("page2.jpg", "page10.jpg"));
	CHECK(!names::NaturalLess("page10.jpg", "page2.jpg"));
	CHECK(names::NaturalLess("001.jpg", "002.jpg"));
	CHECK(names::NaturalLess("Ch1/010.jpg", "Ch2/001.jpg"));
	CHECK(names::NaturalLess("Ch2/099.jpg", "Ch10/001.jpg"));
	CHECK(names::NaturalLess("a/x.jpg", "a0.jpg"));
	CHECK(names::IsPicture("x/Page 01.JPG") && names::IsPicture("p.webp") && !names::IsPicture("ComicInfo.xml"));
	CHECK(names::IsJunk("__MACOSX/._001.jpg") && names::IsJunk(".DS_Store") && names::IsJunk("x/Thumbs.db") && !names::IsJunk("x/001.jpg"));

	// ---- spreads
	{
		const std::vector<std::int8_t> w(7, 0);
		auto s = BuildSpreads(w, true, false);  // 0 | 1 2 | 3 4 | 5 6
		CHECK(s.size() == 4 && s[0].second == -1 && s[1].first == 1 && s[1].second == 2 && s[3].first == 5 && s[3].second == 6);
		s = BuildSpreads(w, true, true);  // 0 | 1 | 2 3 | 4 5 | 6
		CHECK(s.size() == 5 && s[1].second == -1 && s[2].first == 2 && s[4].first == 6 && s[4].second == -1);
		s = BuildSpreads(w, false, false);
		CHECK(s.size() == 7);
		std::vector<std::int8_t> w2 = { 0, 0, 1, 0, 0, 0 };  // 0 | 1 | 2(wide) | 3 4 | 5
		s = BuildSpreads(w2, true, false);
		CHECK(s.size() == 5 && s[1].first == 1 && s[1].second == -1 && s[2].first == 2 && s[3].first == 3 && s[3].second == 4);
		CHECK(SpreadOf(s, 4) == 3 && SpreadOf(s, 5) == 4);
	}

	// ---- archives and the library (test data from tests/make_data.py)
	if (argc > 1) {
		const fs::path root = argv[1];
		std::string    err;
		auto           a = Archive::Open(root / "Frieren Beyond Journey's End" / "Vol 01.cbz", err);
		CHECK(a && a->PageCount() == 12);
		if (a) {
			CHECK(a->PageName(0) == "001.jpg" && a->PageName(1) == "002.jpg" && a->PageName(9) == "010.jpg");
			std::vector<std::uint8_t> bytes;
			CHECK(a->Read(0, bytes) && bytes.size() > 100 && bytes[0] == 0xFF && bytes[1] == 0xD8);
			CHECK(a->Read(11, bytes) && bytes.size() > 100);
		} else {
			std::printf("     %s\n", err.c_str());
		}
		a = Archive::Open(root / "Dragon Ball" / "Volume 2", err);  // a folder
		CHECK(a && a->PageCount() == 3 && a->PageName(0) == "p1.png");
		a = Archive::Open(root / "Broken" / "Vol 1.cbz", err);
		CHECK(!a && !err.empty());

		Library lib = Library::Scan(root);
		for (const auto& v : lib.volumes) {
			std::printf("  volume: %s #%d  (%s)\n", v.series.c_str(), v.number, v.id.c_str());
		}
		for (const auto& p : lib.problems) {
			std::printf("  problem: %s\n", p.c_str());
		}
		CHECK(lib.Find("Frieren Beyond Journey's End", 1) != nullptr);
		CHECK(lib.Find("FrierenBeyondJourneysEnd", 2) != nullptr);
		CHECK(lib.Find("Dragonball", 2) != nullptr);
		CHECK(lib.Find("Frieren Beyond Journey's End", 3) == nullptr);

		Progress pr;
		pr.Set("Frieren Beyond Journey's End/Vol 01.cbz", 5, 12, false);
		pr.Set("Dragon Ball/Volume 2", 2, 3, true);
		const fs::path file = fs::temp_directory_path() / "mr_progress_test.txt";
		CHECK(pr.Save(file));
		Progress back;
		back.Load(file);
		CHECK(back.Get("Frieren Beyond Journey's End/Vol 01.cbz") == 5 && back.PageCount("Frieren Beyond Journey's End/Vol 01.cbz") == 12);
		CHECK(!back.Finished("Frieren Beyond Journey's End/Vol 01.cbz") && back.Finished("Dragon Ball/Volume 2"));
		CHECK(back.Get("nothing") == 0);
	}

	std::printf(g_fail ? "%d FAILED\n" : "all passed\n", g_fail);
	return g_fail ? 1 : 0;
}
