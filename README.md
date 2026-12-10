# NIPNE-pub-list

Two tools that work from your INSPIRE-HEP articles:

- **NIPNE update:** refreshes your publications and citation counts in the NIPNE database.
- **AIS score:** prints your score for a position application.

## Install

**Windows:** you need Visual Studio with the C++ desktop tools.

```powershell
git clone https://github.com/microsoft/vcpkg.git
.\vcpkg\bootstrap-vcpkg.bat
.\vcpkg\vcpkg install curl jsoncpp boost-program-options --triplet x64-windows
.\vcpkg\vcpkg integrate install
git clone -b cl-adi https://github.com/achitan/NIPNE-pub-list.git
```

Open `NIPNE-pub-list.sln`, select **Release** and **x64**, and build. Run the commands below from `x64\Release`, using `.\NIPNE-pub-list.exe`.

**Linux:** install the libraries (Fedora: `gcc-c++ git libcurl-devel jsoncpp-devel boost-devel`), then build.

```bash
sudo apt install g++ git libcurl4-openssl-dev libjsoncpp-dev libboost-program-options-dev
git clone -b cl-adi https://github.com/achitan/NIPNE-pub-list.git
cd NIPNE-pub-list
g++ -O3 -std=c++17 NIPNE-pub-list.cpp ais.cpp -o NIPNE-pub-list -lcurl -ljsoncpp -lboost_program_options -pthread
```

## NIPNE update

> **Warning:** this deletes your NIPNE publications and uploads them again from INSPIRE. Anything you added or corrected by hand is lost.

1. Do a dry run, which changes nothing, and check the `Plan: delete X, upload Y` line:

   ```bash
   ./NIPNE-pub-list -a "surname, name" -u username --dry-run
   ```

2. Run the update. It asks for your NIPNE password:

   ```bash
   ./NIPNE-pub-list -a "surname, name" -u username
   ```

Add `-y 2025` to update one year only. If it stops with an error, fix the cause and run it again.

## AIS score

AIS is the sum over your articles of JIF / N. N is the number of authors up to 5, twice that up to 15, and 100 above 15.

1. Download the "Factor Relativ de Impact" lists from [UEFISCDI](https://uefiscdi.gov.ro/scientometrie-baze-de-date) and build the table. PDF years also need `pdftotext` from [Xpdf](https://www.xpdfreader.com/download.html):

   ```bash
   python tools/rif_to_csv.py rif.csv 2025=RIF2025.xlsx 2018=RIF2018.pdf
   ```

2. Optionally, put official values from JCR in `jif.csv`, as `journal,year,jif` lines. They replace the estimates below.

3. Run it:

   ```bash
   ./NIPNE-pub-list -a "surname, name" --ais --rif-file rif.csv --jif-file jif.csv
   ```

Each article uses the JIF of its publication year. Without one, it uses RIF x 3.7, then the journal's nearest year. These are estimates, and the output counts them.

If the last line says `INCOMPLETE AIS`, the articles under `NOT COUNTED` were left out. Add those journals to `jif.csv` and run it again.

Don't commit `rif.csv` or `jif.csv`: the data can't be redistributed.
