#!/usr/bin/env python3
"""Turn UEFISCDI Relative Impact Factor lists into the journal,year,rif table used by --ais.

Usage: rif_to_csv.py OUTPUT.csv YEAR=FILE [YEAR=FILE ...]
FILE is .xlsx, or .pdf (which needs pdftotext from Xpdf for its -table mode).
"""
import csv
import os
import re
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
import zipfile

MAIN = "{http://schemas.openxmlformats.org/spreadsheetml/2006/main}"
ISSN = r"\d{4}-\d{3}[\dX]"
PDF_ROW = re.compile(rf"^\s*(.+?)\s+({ISSN})\s+(\d+\.\d+|N/A)\s*$")


def column(cell):
    return re.match("[A-Z]+", cell.get("r")).group()


def read_xlsx(path):
    with zipfile.ZipFile(path) as book:
        strings = [
            "".join(t.text or "" for t in item.iter(MAIN + "t"))
            for item in ET.fromstring(book.read("xl/sharedStrings.xml")).findall(MAIN + "si")
        ]
        sheet = ET.fromstring(book.read("xl/worksheets/sheet1.xml"))
    name_col = value_col = None
    issn_cols = []
    for row in sheet.iter(MAIN + "row"):
        cells = {}
        for cell in row.findall(MAIN + "c"):
            value = cell.find(MAIN + "v")
            if value is not None:
                cells[column(cell)] = strings[int(value.text)] if cell.get("t") == "s" else value.text
        if name_col is None:
            for col, text in cells.items():
                if re.search("revista", text, re.I):
                    name_col = col
                if re.search("relativ", text, re.I):
                    value_col = col
                if re.search("issn", text, re.I):
                    issn_cols.append(col)
            continue
        if name_col in cells and value_col in cells:
            issns = {cells[col].strip() for col in issn_cols if col in cells}
            yield cells[name_col].strip(), issns, cells[value_col].strip()


def read_pdf(path):
    handle, text_file = tempfile.mkstemp(suffix=".txt")
    os.close(handle)
    try:
        subprocess.run(["pdftotext", "-table", "-enc", "UTF-8", path, text_file], check=True)
        with open(text_file, encoding="utf-8", errors="replace") as lines:
            for line in lines:
                match = PDF_ROW.match(line)
                if match:
                    yield match.group(1).strip(), {match.group(2)}, match.group(3)
    finally:
        os.unlink(text_file)


def normalize(name):
    return re.sub(r"[^A-Z0-9\u0080-\uffff]", "", name.upper().replace("&", "AND"))


def main(argv):
    if len(argv) < 3:
        sys.exit(__doc__)
    rows = {}
    conflicts = set()
    known_issns = {}
    # Spreadsheets first: they supply the name-to-ISSN pairs that check the PDF rows.
    specs = sorted((spec.split("=", 1) for spec in argv[2:]), key=lambda s: s[1].lower().endswith(".pdf"))
    for year, path in specs:
        if not re.fullmatch(r"\d{4}", year):
            sys.exit(f"Not a year: {year}")
        is_pdf = path.lower().endswith(".pdf")
        kept = rejected = 0
        for name, issns, value in (read_pdf if is_pdf else read_xlsx)(path):
            journal = normalize(name)
            if not is_pdf:
                known_issns.setdefault(journal, set()).update(issns)
            # A long title wraps in the PDFs, leaving only its last words beside the ISSN.
            # Those words can spell another journal's name, but not with that journal's ISSN.
            elif not issns & known_issns.get(journal, set()):
                rejected += 1
                continue
            if value.upper() == "N/A":
                continue
            rif = float(value)
            key = (journal, year)
            if key in rows and rows[key][1] != rif:
                conflicts.add(key)
            rows.setdefault(key, (name, rif))
            kept += 1
        print(f"{year}: {kept} values, {rejected} PDF rows rejected, from {path}")
    # A journal with two different values can't be trusted, so it is left to show as not counted.
    for key in conflicts:
        del rows[key]
    print(f"Dropped {len(conflicts)} journal-years with two different values")
    with open(argv[1], "w", newline="", encoding="utf-8") as out:
        writer = csv.writer(out)
        writer.writerow(["journal", "year", "rif"])
        for (_, year), (name, rif) in sorted(rows.items()):
            writer.writerow([name, year, rif])
    print(f"Wrote {len(rows)} rows to {argv[1]}")


if __name__ == "__main__":
    main(sys.argv)
