# Chat Room Project
## For Software Engineering class under Dr. Liow.
## Made by Ryan Harvey and Eric Schultz from Columbia College.

## Build and run

The client uses Qt 6 Widgets, Network, and Multimedia. The server uses Qt
Network, Qt SQL with the SQLite driver, and Argon2. On Fedora, the development
packages are `qt6-qtbase-devel`, `qt6-qtmultimedia-devel`, and
`libargon2-devel`. The `qt6-qtimageformats` package adds support for more image
formats.

From the project directory, build into a fresh directory:

```sh
cmake -S . -B build-media
cmake --build build-media
./build-media/chat_server
```

In another terminal, run `./build-media/chat_client`, then enter these commands
in the chat window:

```text
/connect 127.0.0.1 5050 Ryan
/register ryan@example.com YourPassword
/login YourPassword
```

Register once. Login joins `#general`. Existing channel commands still work.

## Share media

- Select **Attach file…** to share an image, GIF, video, or audio file from your
  computer. Text in the input box becomes its caption. You can also enter
  `/attach "path to file" Optional caption`.
- Select **Attach link…** or paste a direct HTTP or HTTPS media URL into the input
  box. The sender's client downloads the file and shares a copy with the
  channel. For a command with a caption, enter
  `/attach-link https://example.com/clip.mp4 Optional caption`.
- Images and GIFs appear inline. For video or audio, select **Load media** to
  retrieve the attachment and **Play** to start playback in the transcript.
  Qt Multimedia and the installed codecs determine playback format support.
- Attachments can be up to 32 MiB each. Use the URL of the media file itself.

## Saved history

The server stores accounts, channels, messages, and attachment files on disk.
A channel replays its most recent 100 messages when you join. Older messages
remain in the database. Restarting the server with the same data directory
restores accounts and channels, and the archived media remains available.

On Linux the default directory is `~/.local/share/ChatRoomProject`
(or under `$XDG_DATA_HOME`). To use another directory, run
`./build-media/chat_server 5050 127.0.0.1 /path/to/chat-data`.

Run the protocol smoke test with
`python3 tests/smoke.py ./build-media/chat_server`.
