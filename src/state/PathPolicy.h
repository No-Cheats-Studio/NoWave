// PathPolicy: which file paths from foreign data may be opened (F10, P3-11b).
//
// A plugin state (DAW project, CLI --state, the standalone's saved state) is foreign: its
// <ROOM type="file" id="..."> names a path that NoWave would open. Under Windows a UNC path makes
// the system connect to an SMB server and offer the user's NTLM hash; device names, alternate
// data streams and links lead elsewhere than the path suggests. Only local absolute paths to an
// existing regular file pass:
//   Windows: X:\... with a drive letter; no \\server, \\?\, \\.\, \??\ or // (any separator mix),
//            no device names (CON, PRN, AUX, NUL, COM0-9, LPT0-9, superscript 1-3, CONIN$,
//            CONOUT$; also with an extension or as a folder), no ':' after the drive (streams),
//            no '.'/'..' or empty components, no trailing dot or space, no <>"|?* or control
//            characters, and the name must survive the system code page unchanged (the OBJ/FBX
//            loaders open narrow paths, so a best-fit "CON" from fullwidth letters cannot slip
//            through). The drive must be local: SUBST/DefineDosDevice targets are followed, a
//            redirector (SMB, WebDAV, RDP, ...) or GetDriveType DRIVE_REMOTE is "outside".
//   POSIX:   /... absolute, no '//' and no '.'/'..' or empty components; every folder on the way
//            must be on a local file system (macOS: MNT_LOCAL from the cached mount table; Linux:
//            /proc/self/mountinfo, network and non-block FUSE types are outside); the file must be
//            a regular file (no FIFO, no device).
// Links are inspected, never followed: each component is opened as itself (Windows
// FILE_FLAG_OPEN_REPARSE_POINT, POSIX lstat); a junction or symlink is resolved by reading its
// target and checking that target with the same rules (at most kMaxPathLinks links). A target on
// UNC, a remote drive or a non-local volume is "outside". The lexical rules come first, the file
// system is touched only for a lexically valid path, and the check itself never opens anything on
// a network: the drive is classified from its DOS device target before GetDriveType, the mount of a
// POSIX folder before lstat.
//
// The direct file dialog of the user is not subject to this policy (only foreign data is).
// Accepted residual risk: a local process could swap a component between check and open (TOCTOU);
// such an attacker can write the user's files anyway.
#pragma once

#include <juce_core/juce_core.h>

#include <filesystem>

namespace nowave::state
{
/** Links (junctions, symlinks, SUBST drives) followed while checking one path. */
inline constexpr int kMaxPathLinks = 32;

/** Path syntax: the lexical rules of Windows or POSIX (tests check both on every platform). */
enum class PathStyle
{
    Windows,
    Posix
};

/** The style of this platform. */
PathStyle nativePathStyle() noexcept;

/** Why a path may not be opened. None: allowed. Missing: local and well-formed, but not there. */
enum class PathProblem
{
    None,
    // Lexical (no file system access)
    Empty,
    TooLong,            ///< more than 32767 UTF-16 units (Windows) or 4095 bytes (POSIX)
    InvalidCharacter,   ///< control character or (Windows) one of < > " | ? *
    NotAbsolute,        ///< relative, drive-relative (C:x) or root-relative (\x)
    NetworkPath,        ///< \\server\share or //server/share, any separator mix
    DevicePath,         ///< \\?\, \\.\ or \??\ (device and object namespaces)
    DotComponent,       ///< a "." or ".." component
    EmptyComponent,     ///< two separators in a row or a trailing separator
    StreamOrColon,      ///< ':' after the drive (alternate data stream)
    ReservedName,       ///< CON, NUL, COM1, ... as a component, also with an extension
    TrailingDotOrSpace, ///< Windows drops them, so the name would mean another file
    NarrowEncoding,     ///< (Windows) not representable unchanged in the system code page
    // File system (links are inspected, not followed)
    Missing,           ///< a component or the drive does not exist
    NetworkDrive,      ///< a mapped network drive, a SUBST of a UNC path or another redirector
    LinkOutside,       ///< a junction or symlink whose target is not a local path
    TooManyLinks,      ///< more than kMaxPathLinks links, or a loop
    UnknownLink,       ///< another kind of name-surrogate reparse point (e.g. WSL symlink)
    NotRegularFile,    ///< a folder, a device or a FIFO where the file should be
    NetworkFileSystem, ///< (POSIX) a folder on NFS, SMB, FUSE, autofs, ... or not MNT_LOCAL
    Inaccessible       ///< the file system cannot be inspected (access denied, unknown drive type)
};

/** A short English description for logs; never contains the path. */
const char* describe(PathProblem problem) noexcept;

/** The result of checkForeignFilePath. */
struct PathCheck
{
    PathProblem problem { PathProblem::Inaccessible };
    /** Only when allowed: exactly the checked path in the native encoding, to be opened as is. */
    std::filesystem::path path;

    bool allowed() const noexcept { return problem == PathProblem::None; }
};

/** The lexical rules only (pure, no file system access). None if the path passes them. */
PathProblem lexicalPathProblem(const juce::String& path, PathStyle style);

/**
 * Lexical rules of this platform, then the file system rules (local drive or mount, links
 * inspected and their targets checked, regular file). Never throws, never follows a link before
 * its target is checked and never opens anything on a network. Thread-safe.
 */
PathCheck checkForeignFilePath(const juce::String& path) noexcept;
} // namespace nowave::state
