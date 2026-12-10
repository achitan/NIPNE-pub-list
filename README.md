# NIPNE-pub-list

Copies your published articles from [INSPIRE-HEP](https://inspirehep.net) into the NIPNE publication database, for the yearly evaluation.

Citation counts change over time, so the program doesn't update records in place. It deletes your existing NIPNE entries and uploads them again from INSPIRE, which gives every article a current citation count.

> **A real run permanently deletes entries from NIPNE.** Read [What gets deleted](#what-gets-deleted) and do a `--dry-run` first.

## Installation

### Linux (lxplus)

```bash
git clone -b cl-adi https://github.com/achitan/NIPNE-pub-list.git
cd NIPNE-pub-list

source /cvmfs/sft.cern.ch/lcg/views/LCG_106/x86_64-el9-gcc13-opt/setup.sh
LCG_DIR=/cvmfs/sft.cern.ch/lcg/views/LCG_106/x86_64-el9-gcc13-opt

g++ -O3 -std=c++17 NIPNE-pub-list.cpp -o NIPNE-pub-list -L"$LCG_DIR/lib" -L"$LCG_DIR/lib64" -Wl,-rpath,"$LCG_DIR/lib:$LCG_DIR/lib64" -lcurl -ljsoncpp -lboost_program_options -pthread
```

### Windows (Visual Studio)

1. Install the `x64-windows` vcpkg packages `curl`, `jsoncpp` and `boost-program-options`.
2. Make vcpkg available to Visual Studio:

   ```powershell
   vcpkg integrate install
   ```

3. Open `NIPNE-pub-list.sln`, select the **x64** platform and build. The program and its DLLs end up in `x64\Debug` or `x64\Release`.

Win32 builds need the `x86-windows` packages as well.

## Usage

Always start with a dry run. It logs in, reads from both sites, runs every check and prints the plan, without changing anything on NIPNE:

```bash
./NIPNE-pub-list -a "<surname, name>" -u <nipne_username> --dry-run
```

If the plan looks right, run the same command without `--dry-run`:

```bash
./NIPNE-pub-list -a "<surname, name>" -u <nipne_username>
```

To replace only the articles from one year, add `-y`:

```bash
./NIPNE-pub-list -a "<surname, name>" -u <nipne_username> -y 2025
```

Use your complete name as it appears on INSPIRE. A short or common name can also match other people's papers, so check the article count in the plan.

The same name is written on your records, so `"surname, name"` becomes `Name Surname`. If you type it all in lowercase, each word gets a capital letter, including words like `van der`. To control the spelling exactly, type it as you want it, such as `"van der Berg, Jan"`. The program prints the result as `Author name on records` when it starts.

### Your password

The program asks for your NIPNE password at a hidden prompt, so it never appears on the command line, in your shell history or in the process list. There is no `-p` option any more.

For a script or batch job, set the `NIPNE_PASSWORD` environment variable instead. On Linux, this sets it without showing or saving the password:

```bash
read -rs NIPNE_PASSWORD && export NIPNE_PASSWORD
```

Run `unset NIPNE_PASSWORD` when you're done. Don't write the password into a script or type `NIPNE_PASSWORD=...` directly, because that ends up in a file or your shell history.

The program can also read the password from piped input, if nothing else is set.

### Options

| Option | Meaning |
|---|---|
| `-a`, `--author` | Author name to search for on INSPIRE. Required. |
| `-u`, `--username` | NIPNE username. Required, except with `-t`. |
| `-y`, `--year` | Only delete and upload articles from this year. |
| `--dry-run` | Run every check and print the plan, without deleting or uploading. |
| `--allow-empty` | Accept an empty NIPNE listing, for a first run or recovery after a wipe. |
| `--allow-shrink` | Proceed even if far fewer articles will be uploaded than deleted. **This can permanently delete entries added by hand.** |
| `-s`, `--srifile` | SRI file name. The file is read, but its values aren't used yet. |
| `-t`, `--test` | Only check the command line, then exit. Doesn't contact either site. |
| `--help` | Show the list of options. |

## What a run does

1. Fetches your published articles from INSPIRE.
2. Logs in to NIPNE and reads your current list of publications.
3. Looks up each journal on NIPNE and prints the plan: how many entries to delete and upload.
4. Saves a backup.
5. Deletes the selected entries.
6. Uploads the articles from INSPIRE.
7. Reads the NIPNE list again and checks that it has the expected number of records.

**Steps 1–3 change nothing on NIPNE.** If any of them fails, the program stops before deleting anything. It stops in these cases:

- INSPIRE fails, or returns fewer records than it reports.
- The NIPNE login fails.
- The NIPNE list can't be read, or contains delete links that don't match the entries it found.
- A selected entry has no delete link.
- NIPNE lists no publications at all (override with `--allow-empty`).
- A journal lookup fails, or NIPNE recognises none of the journals.
- It would delete entries and upload nothing.
- It would upload more than 10% fewer articles than it deletes (override with `--allow-shrink`).

## What gets deleted

Without `-y`, a run deletes **every publication in your NIPNE list**, including entries that didn't come from INSPIRE. Only articles from INSPIRE are uploaded again, so these aren't restored:

- Entries you added by hand, such as conference papers, books and patents.
- Anything you corrected by hand, such as the number of authors. It goes back to the INSPIRE value on every run.

If you have manual entries, the 10% check may stop the run. **Don't use `--allow-shrink` unless you accept losing them.** If only a few entries were added by hand, the check won't catch it, so compare the numbers in the plan with what you expect.

With `-y`, only entries with that year in their NIPNE reference are deleted, and only INSPIRE articles from that year are uploaded. If the year on NIPNE and INSPIRE differ for an article, it can end up duplicated.

## What gets uploaded

Each uploaded article has:

- The title, with LaTeX markup simplified.
- The author, built from the `-a` name:
  - `Name Surname,..., ATLAS Collaboration` if ATLAS is among the collaborations INSPIRE lists for the paper.
  - `Name Surname et al.` for any other paper.
- The journal reference and year.
- The citation count **without self-citations**.
- The author count from INSPIRE.

An article is only uploaded if INSPIRE lists it as an `article` and gives a journal name. Conference papers are skipped, even when they appeared in a journal.

If NIPNE doesn't recognise a journal, the program prints a warning and uploads those articles with `tip_revista=2`. Check these warnings, because this may affect how the articles are classified.

## Files it creates

These are written to the folder you run the program from, and git ignores them.

| File | Contents |
|---|---|
| `nipne-backup-<date>-<time>.html` | The NIPNE list page as it was before deleting. |
| `nipne-upload-plan-<date>-<time>.tsv` | The articles the run planned to upload. |
| `nipne-failed-uploads-<date>-<time>.tsv` | The articles that failed to upload, if any. |

The backup is a saved web page, not something the program can restore from. If you need to bring an entry back, you'll have to re-enter it by hand.

Your NIPNE session cookie is kept separately, in a new private folder inside the system temp folder. It's deleted when the program ends, including after an error or Ctrl-C. A forced kill or a crash can leave it behind, in a folder named `nipne-session-*`. Older versions wrote it to `logon.txt` in the current folder, so delete that file if you still have one.

## If something goes wrong

The program exits with a non-zero code on any failure, and prints what happened.

| Message | What happened | What to do |
|---|---|---|
| `ABORTED, nothing was changed on NIPNE` | A check failed before anything was deleted. | Read the reason, fix the cause and run again. |
| `FAILED: could not delete` | Some entries were deleted, nothing was uploaded. | Run the same command again. |
| `FAILED: ... upload(s) did not succeed` | Some articles are missing from NIPNE. | Run the same command again. |
| `FAILED: NIPNE now lists ...` | The final record count is wrong, so there may be duplicates or missing entries. | Check your list on NIPNE, then run the same command again. |
| `NIPNE listed 0 publications` | The list is empty, for example after a run where every upload failed. | Make sure it really is empty on NIPNE, then run again with `--allow-empty`. |

Running again is safe because each run replaces the entries it finds with a fresh copy from INSPIRE.

## Known limitations

- Correct author counts for the papers you worked on directly must be entered by hand, and need re-entering after each full run.
- The `-s` SRI file has no effect yet.
