# Modrinth mod identification and pack comparison

## Scope

A player imports a pack, disables a mod, edits a config and adds a minimap.
When a new release arrives, the player should be able to see what changed
and where their edits would conflict with the release. This design covers
recognition, recording the initial state and a read-only comparison.
Applying updates is a separate operation.

## Identify Mods

In **Edit Instance → Loader mods**, choose **Identify Mods**. MultiMC reads
the top-level enabled and disabled JARs in the instance's mods directory.
It streams each file through SHA-512 in a worker thread. Duplicate file
contents share a lookup, and every filename gets its own result.

The [Modrinth batch endpoint](https://docs.modrinth.com/api/operations/versionsfromhashes/)
receives distinct SHA-512 hashes in batches of up to 200. It receives no
filenames, local paths or file contents. MultiMC checks the individual
files in each returned version for an exact digest match. The project
lookup receives project IDs to obtain display names.

Confirmed matches are cached by hash in `cache/ModrinthPacks/sha512.json`.
An unknown file stays usable. A failed request can be retried without
discarding known results. The report links to the matched release and
allows copying a digest. Identifying a file does not make it pack-managed.

## Check for Updates

**Check for Updates** checks the selected mods, or every mod when none are
selected. MultiMC hashes the whole folder locally to detect renamed copies.
Only distinct hashes from the selection go to Modrinth for recognition
and [update checks](https://docs.modrinth.com/api/operations/getlatestversionsfromhashes/).
The update request also includes the loader, Minecraft version and allowed
release channels.
A release is only updated to releases, a beta to betas or releases, and an
alpha to any type. Fabric builds on Quilt stay on Fabric builds. A version
published earlier is only offered when the installed one does not support
the instance.

Nothing changes until the player confirms the list. All updates and missing
required dependencies are downloaded and verified in a temporary folder first.
MultiMC moves the old files aside, checks their hashes and rolls back the batch
if installation fails. If a file can't be restored, the error includes the
backup location. Disabled mods stay disabled and don't pull in dependencies.
When the latest release is already present but disabled, MultiMC explains
how to switch versions. Symbolic links are left alone.

Download Mods compares the mod ID in the new JAR with the enabled mods and
asks before replacing another version, including one with the same filename.
Both flows follow Modrinth's required dependencies recursively, honor pinned
versions, and reuse compatible enabled files by comparing hashes locally.
Optional dependencies are skipped. A conflicting version or a disabled
required dependency must be resolved before installation can proceed.

## Import snapshot

The importer and comparison use the same [client pack format](https://support.modrinth.com/en/articles/8802351-modrinth-modpack-format-mrpack)
reader. It extracts the selected archive into a temporary folder with a
4 GiB unpacked size limit. It excludes server-only files, treats optional
client downloads as disabled, and layers common overrides followed by
client overrides. A more specific override wins at the same destination.
Enabled and disabled copies of the same file are both kept. On a
case-insensitive filesystem, names differing only by case are one file and
the more specific layer wins.

After download verification, the importer checks that all expected files
are present and match any declared sizes. It then atomically writes
`modrinth-pack.json` beside `instance.cfg` in the staging directory. Schema 1
records the archive SHA-512, display name, version, known project and
release IDs, Minecraft and loader versions, and the pack's file list.
Each entry records its game-relative path, SHA-512, source layer, optional
flag, disabled state and available project ID. The importer computes SHA-512
from the installed file when an older index only provides another checksum.

For text previews the snapshot can also contain the pack's original UTF-8
overrides under `config/`, `defaultconfigs/` or `options.txt`. The limits
are 128 KiB per file and 2 MiB per pack. Local edits are never copied into
the snapshot.

## Compare Pack

Choose **Compare Pack** and select the incoming local `.mrpack`. For older
instances, select the original archive first. Choosing the two archives
explicitly pairs them for this preview. Local files need no Modrinth account
or network access. Indexed files in the selected archives need SHA-512 for
offline comparison.

The three inputs are the import snapshot, current files and components,
and the incoming release. Scan only paths supplied by either pack and
additional JARs in the mods tree. Treat absence as a distinct state. For
mods, pair unique equal digests first, then identical paths including the
disabled suffix, then changes of enabled state and finally unique project
IDs from the recognition cache or Modrinth download URLs. A local file
can already match the incoming release even if it has never been identified.
If an update would overwrite a different local file or two proposed files
would share a destination, the report flags a conflict.
Ambiguous replacements are flagged for review. A filename pattern alone
cannot establish that two different releases belong to the same project.
An unidentified mod added by the player or removed from the pack only
flags an incoming mod whose filename matches up to the version number.

Symbolic links are followed for reading. A local path that cannot be read
is flagged on its own row and the rest of the comparison continues.

| First matching condition | Recommendation |
| --- | --- |
| All three states agree | Omit the row |
| Local and incoming agree | Already matches |
| Local matches the original | Add, update or remove according to the incoming release |
| Incoming matches the original | Keep local, including deletions |
| Both changed differently | Conflict |

An independent local enable or disable choice carries across a matched
release change when the pack default stays the same. The report includes
component changes, full hashes in file tooltips, and side-by-side text
for eligible config files. It never downloads the incoming mods, deletes
files, advances the snapshot or writes to the instance.

## Follow-up for applying updates

Before adding an Apply action, require explicit conflict choices, verify
staged files, recheck for edits since preview and agree on recovery after
interruption. On success the new base should be the incoming pack as
published. A retained local edit must still be identifiable when a later
pack changes the same file again.
