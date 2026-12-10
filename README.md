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
g++ -O3 -std=c++17 NIPNE-pub-list.cpp -o NIPNE-pub-list -lcurl -ljsoncpp -lboost_program_options -pthread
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

## If something goes wrong

Read the message the program prints. If it says it stopped or that something failed, fix the cause and run the same command again.

To see all options, run the program with `--help`.
