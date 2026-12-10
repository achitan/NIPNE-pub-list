# NIPNE-pub-list

Copies your published articles from INSPIRE-HEP into the NIPNE publication database, with up-to-date citation counts.

> **Warning:** a run deletes your publications from NIPNE and uploads them again from INSPIRE. Anything you added or corrected by hand, such as conference papers or author counts, is **not** restored. Always do a dry run first.

## Install

### Windows

You need Visual Studio with the C++ desktop tools. In PowerShell, in a folder of your choice:

```powershell
git clone https://github.com/microsoft/vcpkg.git
.\vcpkg\bootstrap-vcpkg.bat
.\vcpkg\vcpkg install curl jsoncpp boost-program-options --triplet x64-windows
.\vcpkg\vcpkg integrate install
git clone -b cl-adi https://github.com/achitan/NIPNE-pub-list.git
```

Open `NIPNE-pub-list\NIPNE-pub-list.sln`, select **Release** and **x64**, then choose **Build > Build Solution**. The program is created in `x64\Release`.

### Linux

Install the libraries.

Ubuntu or Debian:

```bash
sudo apt install g++ git libcurl4-openssl-dev libjsoncpp-dev libboost-program-options-dev
```

Fedora or RHEL:

```bash
sudo dnf install gcc-c++ git libcurl-devel jsoncpp-devel boost-devel
```

Then build:

```bash
git clone -b cl-adi https://github.com/achitan/NIPNE-pub-list.git
cd NIPNE-pub-list
g++ -O3 -std=c++17 NIPNE-pub-list.cpp ais.cpp -o NIPNE-pub-list -lcurl -ljsoncpp -lboost_program_options -pthread
```

## Use

Replace `surname, name` with your name as it appears on INSPIRE, and `username` with your NIPNE username. The program asks for your NIPNE password; nothing appears as you type.

The commands below are for Linux. On Windows, go to the `x64\Release` folder and start them with `.\NIPNE-pub-list.exe` instead of `./NIPNE-pub-list`.

**1. Do a dry run.** This changes nothing on NIPNE:

```bash
./NIPNE-pub-list -a "surname, name" -u username --dry-run
```

Check the author name it prints and the `Plan: delete X, upload Y` line.

**2. Update NIPNE:**

```bash
./NIPNE-pub-list -a "surname, name" -u username
```

**To update only one year,** add `-y`:

```bash
./NIPNE-pub-list -a "surname, name" -u username -y 2025
```

## AIS score

Prints an author's score for a position application. It only reads INSPIRE and never touches NIPNE, so it needs no username or password.

**How it works:**

1. Fetch the author's published journal articles from INSPIRE, with each article's journal, year and author count.
2. Find a JIF for each article, in this order:
   - the JIF for the article's year from `jif.csv`
   - the Relative Impact Factor (RIF) for that year from `rif.csv`, times 3.7
   - the journal's nearest year, if neither file has that year
3. Score each article as JIF / N, where N comes from the number of authors:

   | Authors | N |
   |---|---|
   | 5 or fewer | the number of authors |
   | 6 to 15 | twice the number of authors |
   | more than 15 | 100 |

4. Add up the scores and print the total.

> **Warning:** RIF x 3.7 and nearest-year values are estimates. The factor 3.7 matched published JIFs for multidisciplinary physics journals in 2025, but can be well off for other journals and years. Put the official values for your main journals in `jif.csv`.

### Prepare the tables

Neither table is in this repository, because the data is not ours to redistribute. `.gitignore` keeps them out, so don't commit them.

**1. Build `rif.csv`.** Download the "Factor Relativ de Impact" list for each year from the [UEFISCDI page](https://uefiscdi.gov.ro/scientometrie-baze-de-date). 2019 onwards are `.xlsx` files, and 2015 to 2018 are PDFs. Then run this with Python 3, giving every year you downloaded:

```bash
python tools/rif_to_csv.py rif.csv 2025=RIF2025.xlsx 2024=RIF2024.xlsx 2018=RIF2018.pdf
```

The PDFs need `pdftotext` from [Xpdf](https://www.xpdfreader.com/download.html) on your `PATH`; the version from Poppler won't work. Include at least one `.xlsx` file, because PDF rows are checked against the ISSNs in the spreadsheets.

**2. Create `jif.csv` (optional).** Add one line per journal and year, using the values from Journal Citation Reports:

```
journal,year,jif
Physical Review D,2024,<value>
Journal of High Energy Physics,2024,<value>
```

Use the full journal name or the INSPIRE short name, such as `Phys.Rev.D`. Semicolons, tabs and decimal commas also work, so a spreadsheet export is fine.

### Run it

Replace `J.Doe.1` with your INSPIRE author identifier. You can leave out either table.

```bash
./NIPNE-pub-list -a "J.Doe.1" --ais --jif-file jif.csv --rif-file rif.csv
```

On Windows, start the command with `.\x64\Release\NIPNE-pub-list.exe` instead of `./NIPNE-pub-list`.

### Read the result

The output has one line per journal, with these columns:

| Column | Meaning |
|---|---|
| `Articles` | articles in that journal |
| `JIF` | articles scored with a value from `jif.csv` |
| `RIF*` | articles scored with RIF x 3.7 |
| `Other yr` | articles scored with a value from another year; these are also counted under `JIF` or `RIF*` |
| `AIS` | the journal's share of the score |

If the last line says `TOTAL AIS`, every article was counted.

If it says `INCOMPLETE AIS`, the articles listed under `NOT COUNTED` were left out. This usually means a journal has a different name in the tables. Add a line for it to `jif.csv` under the name shown, then run the command again.

## If something goes wrong

Read the message the program prints. If it says it stopped or that something failed, fix the cause and run the same command again.

To see all options, run the program with `--help`.
