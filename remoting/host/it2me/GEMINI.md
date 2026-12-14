# IT2Me (Remote Support) Implementation

This directory contains the host-side logic for "Remote Support" (IT2Me), which
is architecturally distinct from the persistent "Remote Access" (Me2Me) host.

## Key Differences from Me2Me

*   **No persistent service:** IT2Me is not a service. The host class is
    started by whatever process owns the session.
*   **Security Context:** It runs in the user's session without privileged
    access to the system.
*   **User Invitation:** Requires a human at the host to generate a 12-digit
    access code.

## Core Components

*   **Host Implementation:** `remoting/host/it2me/it2me_host.cc`
    *   This class manages the WebRTC connection and session lifecycle for
        IT2Me.
*   **Confirmation Dialogs:** `it2me_confirmation_dialog_*.cc`
    *   Platform-specific UI to ensure the user explicitly approves the
        connection.

## Landmines & Warnings

1.  **Strict Lifecycle:** When the owning process stops, the session ends
    immediately. There is no "daemon" to restart it.
2.  **No Privilege Escalation:** NEVER attempt to perform privileged operations
    from IT2Me. It is designed to be sandboxed to the user's permissions.
3.  **ChromeOS Stability:** On ChromeOS, the IT2Me host runs INSIDE the Chrome
    browser binary. A crash in the host code will crash the entire browser
    session (and potentially the OS session). Extreme care must be taken with
    memory safety and stability.

## Common Queries for Gemini

Use these for RAG deep dives:
*   "IT2Me host session lifecycle and connection setup"
*   "Remote Support (IT2Me) authentication and session setup"
*   "IT2Me confirmation dialog implementation and platform differences"
