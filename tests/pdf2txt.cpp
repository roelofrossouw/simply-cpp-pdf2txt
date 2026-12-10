// sc::pdf2txt: PDFs written with sc::mupdf::writer (in the temporary directory, not kept) read back:
// pages, headings, anchors, a table, OCR for pages without enough text, the options and the limits.
#include <sc/pdf2txt/pdf2txt.h>

#include "sc_test.h"

#include <sc/mupdf/mupdf_writer.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <iostream>
#include <string>
#include <vector>

namespace {
    const std::string paragraph[] = {
        "The insured named in this schedule is covered for the sections shown below, subject to the terms,",
        "conditions and exclusions of the policy wording, which forms part of this contract of insurance and",
        "must be read together with it. Premiums are payable monthly in advance by debit order on the date",
        "agreed with the broker. Cover lapses when a premium is not paid within the days of grace allowed,",
        "and claims must be reported within thirty days of the event that gives rise to them.",
    };

    // A schedule-like page: a big title, a bold heading, a paragraph and a three-column table.
    void schedule_page(sc::mupdf::writer &pdf) {
        pdf.draw(sc::graphics::text{"Policy Schedule", {72, 80}, {"sans-serif", 24}});
        pdf.draw(sc::graphics::text{"Insured details", {72, 130}, sc::graphics::font::bold("sans-serif", 10)});
        double y = 160;
        for (const auto &line: paragraph) {
            pdf.draw(sc::graphics::text{line, {72, y}, {"sans-serif", 10}});
            y += 13;
        }
        const std::vector<std::vector<std::string> > rows{{"Section", "Sum insured", "Premium"},
                                                          {"Motor", "R 250 000", "R 1 200"},
                                                          {"Buildings", "R 1 500 000", "R 850"}};
        y += 30;
        for (const auto &row: rows) {
            double x = 72;
            for (const auto &cell: row) {
                pdf.draw(sc::graphics::text{cell, {x, y}, {"sans-serif", 10}});
                x += 160;
            }
            y += 16;
        }
    }

    bool contains(const std::string &text, const std::string &part) { return text.find(part) != std::string::npos; }
}

int main() {
    using namespace sc::pdf2txt;
    const auto directory = std::filesystem::temp_directory_path() / "sc-pdf2txt-test";
    std::filesystem::remove_all(directory);
    std::filesystem::create_directories(directory);
    const auto file = directory / "schedule.pdf";
    {
        sc::mupdf::writer pdf{file};
        schedule_page(pdf);
        pdf.new_page(); // nothing on it
        pdf.new_page();
        pdf.draw(sc::graphics::text{"Page three has a line, too little to go on.", {72, 100}, {"sans-serif", 10}});
        pdf.new_page();
        schedule_page(pdf);
        pdf.close();
    }

    std::vector<int> ocr_pages;
    const page_reader ocr = [&](const sc::mupdf::page &page) {
        ocr_pages.push_back(page.number());
        return std::string{"OCR of page "} + std::to_string(page.number()) + "\n";
    };
    std::vector<std::string> said;
    const progress_report progress = [&](const std::string &message) { said.push_back(message); };

    SECTION("Pages with text as markdown with anchors, the rest by OCR");
    figures counted;
    const auto text = document_text(file, {}, ocr, progress, &counted);
    if (std::getenv("SC_PDF2TXT_SHOW")) std::cout << text << std::endl;
    CHECK(text.starts_with("<page 1>\n# Policy Schedule\n"));
    CHECK(contains(text, "### Insured details\n"));
    CHECK(contains(text, "[b1] The insured named in this schedule is covered"));
    CHECK(contains(text, "contract of insurance and must be read")); // the lines reflowed
    CHECK(contains(text, "[b2] | Section | Sum insured | Premium |\n|---|---|---|\n| Motor | R 250 000 | R 1 200 |\n| Buildings | R 1 500 000 | R 850 |\n"));
    CHECK(contains(text, "<page 2>\nOCR of page 2\n<page 3>\nOCR of page 3\n<page 4>\n(the same text as page 1)\n"));
    CHECK((ocr_pages == std::vector<int>{2, 3}));
    CHECK_EQ(counted.repeated_pages, 1);
    CHECK_EQ(counted.pages, 4);
    CHECK_EQ(counted.ocr_pages, 2);
    CHECK((said.size() == 4 && said[0] == "Doing OCR on page 2" && said[1].starts_with("Done OCR on page 2 -> ")));

    SECTION("repeated_text false: a page the same as an earlier one is given again");
    const auto again = document_text(file, {.repeated_text = false}, ocr);
    CHECK(contains(again, "<page 4>\n# Policy Schedule\n"));
    CHECK(contains(again.substr(again.find("<page 4>")), "[b1] The insured")); // anchors start again on each page

    SECTION("Without OCR: a page without text is left out, a short one kept");
    const auto plain = document_text(file);
    CHECK(!contains(plain, "<page 2>"));
    CHECK(contains(plain, "<page 3>\n[b1] Page three has a line, too little to go on.\n\n<page 4>\n"));

    SECTION("Anchors through the document, no anchors, no page marks");
    const auto numbered = document_text(file, {.numbering = anchor_numbering::document, .repeated_text = false});
    CHECK(contains(numbered.substr(numbered.find("<page 4>")), "[b4] The insured")); // b1, b2 on page 1, b3 on page 3
    const auto bare = document_text(file, {.layout = {.anchors = false}, .page_marks = false});
    CHECK(bare.starts_with("# Policy Schedule\n"));
    CHECK(!contains(bare, "[b") && !contains(bare, "<page"));

    SECTION("One page's markdown, and a document in memory");
    const sc::mupdf::document document{file};
    int block = 5;
    const auto page_one = page_markdown(document.page(0), {}, &block);
    CHECK(page_one.starts_with("# Policy Schedule\n"));
    CHECK(contains(page_one, "[b6] The insured"));
    CHECK_EQ(block, 7);
    CHECK(page_markdown(document.page(1)).empty());
    std::ifstream in{file, std::ios::binary};
    const std::string bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    CHECK_EQ(document_text(sc::mupdf::document::from_memory(bytes)), plain);

    SECTION("max_pages: pages after it aren't read");
    ocr_pages.clear();
    const auto first = document_text(file, {.max_pages = 1}, ocr);
    CHECK(!contains(first, "<page 2>"));
    CHECK(ocr_pages.empty());

    SECTION("max_size: no new page once reached, and a page stops at a block");
    const auto short_text = document_text(file, {.max_size = 100}, ocr);
    CHECK(short_text.starts_with("<page 1>\n"));
    CHECK(!contains(short_text, "<page 2>"));
    CHECK(!contains(short_text, "| Motor"));

    SECTION("A table whose rows wrap over several lines, label lines, leader dots, what repeats in the margins");
    const auto form = directory / "form.pdf";
    {
        sc::mupdf::writer pdf{form};
        for (int n = 1; n <= 4; ++n) {
            if (n > 1) pdf.new_page();
            pdf.draw(sc::graphics::text{"Policy number: P12345", {72, 30}, {"sans-serif", 8}}); // the running header
            pdf.draw(sc::graphics::text{"Page " + std::to_string(n) + " of 4", {480, 30}, {"sans-serif", 8}});
            pdf.draw(sc::graphics::text{"Plan number: 4005417293", {72, 80}, sc::graphics::font::bold("sans-serif", 10)});
            pdf.draw(sc::graphics::text{"Total premium ........................ R " + std::to_string(100 * n), {72, 110}, {"sans-serif", 10}});
            // Cover section | Details | Sum insured | Premium, the second row's details over three lines
            const double x[] = {72, 180, 360, 460};
            const std::vector<std::vector<std::string> > rows{{"Cover section", "Details", "Sum insured", "Premium"},
                                                              {"Motor", "Primary driver: A Driver", "R 250 000", "R 1 200"},
                                                              {"", "FORD RANGER 3.2", "", ""},
                                                              {"", "Car hire", "", "R 145"},
                                                              {"Building", "12 Main Road", "R 1 500 000", "R 850"}};
            double y = 150;
            for (const auto &row: rows) {
                for (size_t c = 0; c < row.size(); ++c)
                    if (!row[c].empty()) pdf.draw(sc::graphics::text{row[c], {x[c], y}, {"sans-serif", 10}});
                y += 14;
            }
            // a second table: a header of short words right-aligned over wider amounts, which start
            // further left than their heading
            const std::vector<std::vector<std::pair<double, std::string> > > dues{{{72, "Section"}, {430, "renewal"}, {530, "due"}},
                                                                                {{72, "Household contents"}, {400, "2,229.26"}, {497, "2,229.26"}},
                                                                                {{72, "Motor vehicles"}, {400, "1,561.21"}, {497, "1,071.00"}}};
            double dy = 240;
            for (const auto &row: dues) {
                for (const auto &[x, text]: row) pdf.draw(sc::graphics::text{text, {x, dy}, {"sans-serif", 10}});
                dy += 14;
            }
            pdf.draw(sc::graphics::text{"Page " + std::to_string(n) + " text that differs: " + std::string(static_cast<size_t>(n), 'x'), {72, 340}, {"sans-serif", 10}});
        }
        pdf.close();
    }
    figures form_figures;
    const auto read = document_text(form, {}, {}, {}, &form_figures);
    if (std::getenv("SC_PDF2TXT_SHOW")) std::cout << read << std::endl;
    CHECK(contains(read, "| Cover section | Details | Sum insured | Premium |\n|---|---|---|---|\n| Motor | Primary driver: A Driver | R 250 000 | R 1 200 |\n"
                         "|  | FORD RANGER 3.2 |  |  |\n|  | Car hire |  | R 145 |\n| Building | 12 Main Road | R 1 500 000 | R 850 |\n"));
    CHECK(contains(read, "| Section | renewal | due |\n|---|---|---|\n| Household contents | 2,229.26 | 2,229.26 |\n| Motor vehicles | 1,561.21 | 1,071.00 |\n"));
    CHECK(!contains(read, "# Plan number")); // a field, not a heading
    CHECK(contains(read, "Total premium \u2026 R 100"));
    CHECK(contains(read, "Policy number: P12345")); // the first time
    CHECK_EQ(read.find("Policy number: P12345"), read.rfind("Policy number: P12345"));
    CHECK(!contains(read, "Page 2 of 4"));
    CHECK(form_figures.repeated_lines >= 6);
    const auto as_before = document_text(form, {.layout = {.table_wrapped_rows = false, .tidy_text = false, .label_headings = true},
                                                .repeated_margins = false});
    CHECK(contains(as_before, "Page 2 of 4"));
    CHECK(contains(as_before, "### Plan number: 4005417293"));
    CHECK(contains(as_before, "........................"));

    SECTION("Amounts near the top of each page are kept; a letterless running header is left out only when exactly the same");
    const auto amounts = directory / "amounts.pdf";
    {
        sc::mupdf::writer pdf{amounts};
        const std::vector<std::string> sums{"26 890,00", "320 000,00", "42 000,00", "7 000,00"};
        for (int n = 1; n <= 4; ++n) {
            if (n > 1) pdf.new_page();
            pdf.draw(sc::graphics::text{"10/12/2026", {480, 20}, {"sans-serif", 8}}); // the same on every page
            pdf.draw(sc::graphics::text{std::to_string(10 + n) + " CUSTOM BUSINESS DESKTOP", {72, 40}, {"sans-serif", 10}});
            pdf.draw(sc::graphics::text{"R", {300, 40}, {"sans-serif", 10}});
            pdf.draw(sc::graphics::text{sums[static_cast<size_t>(n - 1)], {360, 40}, {"sans-serif", 10}});
            pdf.draw(sc::graphics::text{"Item text on page " + std::to_string(n), {72, 300}, {"sans-serif", 10}});
        }
        pdf.close();
    }
    const auto with_amounts = document_text(amounts);
    if (std::getenv("SC_PDF2TXT_SHOW")) std::cout << with_amounts << std::endl;
    for (const char *sum: {"26 890,00", "320 000,00", "42 000,00", "7 000,00"}) CHECK(contains(with_amounts, sum));
    CHECK(contains(with_amounts, "10/12/2026")); // the first time
    CHECK_EQ(with_amounts.find("10/12/2026"), with_amounts.rfind("10/12/2026"));

    SECTION("Text after a gap on the same row joined, words broken at a line end, bare page numbers, bullets");
    const auto note = directory / "note.pdf";
    {
        sc::mupdf::writer pdf{note};
        for (int n = 1; n <= 4; ++n) {
            if (n > 1) pdf.new_page();
            // a label and its value, a bullet and its item, a number and its heading: each after a gap
            pdf.draw(sc::graphics::text{"DATE:", {72, 200}, {"sans-serif", 10}});
            pdf.draw(sc::graphics::text{"01 March 2012", {200, 200}, {"sans-serif", 10}});
            pdf.draw(sc::graphics::text{"•", {90, 230}, {"sans-serif", 10}});
            pdf.draw(sc::graphics::text{"references to sections are to sections of the Act;", {108, 230}, {"sans-serif", 10}});
            pdf.draw(sc::graphics::text{"1.", {72, 270}, sc::graphics::font::bold("sans-serif", 10)});
            pdf.draw(sc::graphics::text{"Purpose", {108, 270}, sc::graphics::font::bold("sans-serif", 10)});
            pdf.draw(sc::graphics::text{"A loan granted on page " + std::to_string(n) + " at a low-", {72, 300}, {"sans-serif", 10}});
            pdf.draw(sc::graphics::text{"interest rate is not a bursary, and its non-", {72, 313}, {"sans-serif", 10}});
            pdf.draw(sc::graphics::text{"fulfilment has tax consequences for the student concerned.", {72, 326}, {"sans-serif", 10}});
            pdf.draw(sc::graphics::text{std::to_string(n), {297, 810}, {"sans-serif", 9}}); // the page number alone
        }
        pdf.close();
    }
    figures note_figures;
    const auto noted = document_text(note, {.repeated_text = false}, {}, {}, &note_figures);
    if (std::getenv("SC_PDF2TXT_SHOW")) std::cout << noted << std::endl;
    CHECK(contains(noted, "[b1] DATE: 01 March 2012\n"));
    CHECK(contains(noted, "- references to sections are to sections of the Act;\n"));
    CHECK(!contains(noted, "•"));
    CHECK(contains(noted, "### 1. Purpose\n"));
    CHECK(!contains(noted, "] ### 1.")); // a heading alone: no anchor
    CHECK(contains(noted, "at a low-interest rate is not a bursary, and its non-fulfilment has tax consequences"));
    CHECK(!contains(noted, "- interest") && !contains(noted, "- fulfilment"));
    for (int n = 1; n <= 4; ++n) CHECK(!contains(noted, "] " + std::to_string(n) + "\n")); // not even the first
    CHECK_EQ(note_figures.repeated_lines, 4);

    SECTION("junk_share: characters that aren't text");
    CHECK_EQ(junk_share(""), 0.0);
    CHECK_EQ(junk_share("Claims history for the policy: R 1 234,56 \xE2\x80\x93 paid"), 0.0);    // an en dash
    CHECK_EQ(junk_share("Versekerde bedrag \xC3\xAB \xE2\x82\xAC"), 0.0);                       // ë and €
    CHECK_EQ(junk_share("\xE4\xB8\x80\xE4\xB8\x81" "ab"), 0.5);                                   // two CJK of four
    CHECK_EQ(junk_share("\xEF\xBF\xBD\xEF\xBF\xBD"), 1.0);                                     // replacement characters
    CHECK_EQ(junk_share("\x01\x02" "ab"), 0.5);                                                       // control characters

    SECTION("A file that isn't a PDF throws");
    CHECK_THROWS_AS((void) document_text(directory / "missing.pdf"), std::exception);

    std::filesystem::remove_all(directory);
    TEST_SUMMARY();
}
