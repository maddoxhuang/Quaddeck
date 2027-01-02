# QuadDeck changelog

Public releases start at 1.0.0. See [README.md](README.md) for current usage and upgrade instructions.

## 2.1.0 (2027-01-02)

Emby lists gain four new orders, a filter for what is half watched and a way to jump to a letter. Playlists can be edited from the browser, and the audio track and subtitle you pick are reported to the server, which can remember them. Subtitles can come back for a moment after a step back, and **Smart fill** sits between Fit and Fill.

### Emby lists

- **Sort** adds **Play count**, **Resolution**, **Bitrate** and **Frame rate**, the most first. Choosing one again reverses it. Equal titles stay in name order.
- Sorted by size, **Added**, **Released**, **Played**, play count, resolution, bitrate or frame rate, each video shows that value beside its length. Nothing is shown where the server has no value.
- Search results sorted by **Released** or **Played** now follow those dates. They used to fall back to the name.
- **In progress** lists the half-watched videos of the open library or folder, including its subfolders. It applies to the page and is not saved. In a TV library **Filter** is hidden while it is on, because the server cannot match episodes by their show's genre, tag or studio.
- Libraries, folders, playlists and favorites sorted by name have **Go to letter** at the end of **Sort** once they hold more than 30 entries. Digits and signs share one key, and Chinese characters, kana and Hangul have a line each. Folders and videos listed apart are counted apart, and where both are long the menu offers **Go to folder** and **Go to video**.

### Continue watching and playlists

- With more than 12 titles in **Continue watching**, **Show all** opens the whole list. The server sets its order, so it has no Sort.
- Right-click a title there and choose **Remove from Continue watching**. Its position is kept, and playing it again brings it back.
- Right-click a video and choose **Add to playlist** to add it to an existing playlist or to a new one. A video the playlist already holds is not added twice. If the server gives no clear answer when a playlist is created, QuadDeck checks whether it exists before sending the request again.
- On a playlist's page, **Remove from this playlist** takes out one entry. The video itself stays on the server, and the entry playing continues. A video added later joins what is playing once the playlist is shown again in the same order.
- These commands change data on your Emby server.

### Emby playback

- The audio track and subtitle you choose are reported to the server, including **Off**. With an Emby account set to remember its selections, the video opens the same way next time in any client. In QuadDeck, a language chosen under **F5 → Audio → Preferred audio language** still comes before the remembered audio track. Tracks QuadDeck picks by language, subtitle files loaded from your computer and lines hidden with the subtitle key are not reported.
- The server's own default tracks are reported as well, so that it does not forget an earlier choice. It may then remember those defaults, and a later change of the account's languages does not reach videos already opened.
- **Skip credits** goes to the end of the credits and plays on where the server marks that end, so a scene after them is not lost. Otherwise it ends the video as before. End marks need Emby 4.11.
- **Skip commercials** appears during a commercial break the server has read from an `.edl` file, which needs Emby 4.11. Nothing is skipped without a click. `.edl` files beside local videos are not read.
- The information page names Dolby Vision with its profile, HDR10+, HDR10, HLG, Dolby Atmos and DTS:X where the server reports them. This describes the file, not the player's output.

### Picture and subtitles

- **Smart fill** enlarges the picture until it fills its pane or a tenth of its width or height is cut. It works for local and Emby videos.
- Zoom moves in steps of 5% up to 150%, then 25%. Turn the wheel over **Zoom** in the bar's view menu to adjust it. After a step from the right-click menu, the same key stays under the pointer for the next one.
- After a step back of up to a minute, subtitles that are off appear until about three seconds past where you were. Your subtitle choice does not change. Turn this off with **F5 → Subtitles → Show after skipping back**.
- **Chapters** opens at the chapter playing. Other long submenus open at the chosen line.

### Fixes

- A specially made file with an extremely long sound frame could close the player with every video in it. Now only that video's sound stops, and the reason is written to `QuadDeck.log`.
- After an Emby sort that local folders do not have, such as **Released**, the folder list no longer turns to reverse name order.
- A sort key no longer reloads a show's seasons or a season's episodes, which keep the server's order.

### Compatibility

- Settings, video sets and visual presets keep the formats of 2.0.1: **QCONFIG 34**, **QSETS 1** and **QSTYLE 4**. Version 2.0.1 shows a video saved with Smart fill as Fit, and a folder saved with one of the new orders by Updated.

## 2.0.1 (2026-12-31)

NVIDIA frame generation and denoising can now fetch the files they need from the settings window. The settings pages share one layout, and the bottom bar's menus are easier to read.

### Video effects

- **F5 → Picture → NVIDIA runtime** downloads the libraries for NVIDIA VFG and AI Denoise from NVIDIA, about 228 MB. They work without a restart. The row appears only with an NVIDIA graphics card.
- The download shows its progress, can be cancelled and continues after a dropped connection. **Try again** fetches only what is missing.
- Each file must match the SHA-256 published by NVIDIA. The files and NVIDIA's license terms are kept in `%LOCALAPPDATA%\QuadDeck\nvvfx`, where a newer QuadDeck finds them. Libraries placed by hand in `nvvfx\libs` beside the executable still take priority.
- Without the files, neither effect is attempted and the page says what is missing.

### Settings window

- The pages are now **General**, **Playback**, **Audio**, **Subtitles**, **Picture**, **Video** and **Keys**. The window first opens on General.
- Sliders sit on one line with their names where there is room. Delays have minus and plus buttons, with a reset between them.
- **Subtitles** picks the track from a drop-down list. **Playback** names each video beside its offset. **Picture** groups the four NVIDIA options under **Enhancement**, and choosing the **Normal** shader replaces **Disable shader**.
- The whole window uses one background. Names that do not fit are shortened in the middle, so episode numbers and file extensions stay visible.

### Bottom bar and lists

- Sound tracks show their title or full language name with the format beside it, such as `Japanese` and `AAC Stereo`. Tracks with neither are numbered.
- Zoom in the bar's view menu is one row that stays open and shows the current percentage. Click the percentage to reset it.
- The sidebar opens by itself only after the pointer rests for 0.3 seconds at the middle of the window's right edge. It now also closes when the pointer moves to the bottom bar.
- In Emby lists, the title of the video under the pointer or already open scrolls when it is too long. Pointing at the right end of a row shows a button that adds the video, or closes it if it is open.

### Compatibility

- Settings, video sets and visual presets keep the formats of 2.0.0: **QCONFIG 34**, **QSETS 1** and **QSTYLE 4**.

## 2.0.0 (2026-12-29)

QuadDeck now puts the selected video, timeline and playback controls on one bar. A new four-pane icon identifies the player in Windows.

### Playback and layout

- Click a picture or its number to select it. The bar follows that selection in Independent mode and shows the group in Linked mode. **Controls** puts audio, subtitles, speed, view, offset and repeat on one row per video.
- Drag upwards while seeking to slow horizontal movement by a factor of 4, 16 or 64. Move A and B directly on the timeline to adjust a loop.
- Automatic layout fits portrait videos side by side and gives mixed aspect ratios more useful space. **Sound follows Solo** can switch the audio to the enlarged pane and restore the previous mix on return.
- Right-click a picture and choose **More for this video** for less frequently used controls. Menu choices and timeline drags stay tied to the intended video when a pane changes.

### Browsing and subtitles

- Switch between Emby, Folder, Video sets and Subtitles in the sidebar. Expand the Emby library to fill the window. Lists keep the visible entry in place as their layout changes.
- Long card titles scroll after a pause. Cards show total and remaining time together where space permits.
- Emby remembers the Favorites filter by account, server, folder and search scope. Selecting the current video from a different list changes its queue without restarting playback.
- Emby handles failed sign-in storage more explicitly and checks which files a delete confirmation covers. Server deletion remains disabled by default.
- Press **Alt+E** to follow text subtitles, jump to a line or align it with the current picture. Enable **Filter by external subtitles** in General to add the **External subs** filter to local and Emby lists.
- Navigate settings from the keyboard, including search results, drop-downs and numeric controls.

### Video effects

- Optional NVIDIA VFX denoising and frame generation work with one video or Solo. Eligible frame generation targets 60 fps. Denoising and frame generation run before upscaling and HDR.
- Both options start off and need compatible hardware and separately supplied runtime libraries. The portable ZIP does not bundle NVIDIA VFX or CUDA.

### Compatibility

- Back up settings before upgrading. Version 2.0.0 reads 1.8.0 settings and writes **QCONFIG 34**, which 1.8.0 cannot read. Video sets and visual presets stay at **QSETS 1** and **QSTYLE 4**.
- The previous global Favorites filter does not carry over to individual folders. Turn it on in the folders where you want it.

## 1.8.0 (2026-12-09)

This release adds what other Emby clients have and QuadDeck lacked: played
marks, Next up and each library's latest on the home page, chapters, Skip
intro and Skip credits, filters, and trailers, extras and similar titles on
an information page. The browser keeps its pictures on disk and returns to
a page with Back as it was left. The seek bar shows a picture of the point
under the pointer, the list can loop, each folder can keep its own sort and
All videos, and the settings window has a search box. Settings move to
`QCONFIG 31`, which 1.7.0 and earlier cannot read; styles stay `QSTYLE 4`
and video sets `QSETS 1`.

### Seek bar and time

- Show a picture of the point under the pointer above the time over the
  bottom bar's seek bar or a pane's: the keyframe at or before that point,
  160 wide (scaled with the interface), in the video's shape and rotation,
  edged in its pane's colour. In a Linked group every video with a picture
  at that moment shows one, side by side. Each pane decodes keyframes alone
  in a separate software decoder that does not touch playback, maps HDR
  simply to SDR, and lets the file go after about 10 seconds unused. Turn it
  off with `Preview pictures over the seek bar` in `F5 → General`.
- Add `Progress line at the bottom while the controls are hidden` in
  `F5 → General`, off by default: a 2-pixel line along the window's lower
  edge while the bar is hidden, one across the window for a single video or
  a Linked group, one under each pane in Independent mode.
- Thicken that line to 4 pixels for about 1.5 s after `←` or `→`, whether or
  not it is on, under only the moved pane in Independent mode.
- Draw a volume bar after the `Volume N%` notice.
- Click the time on the bottom bar or a pane's strip to switch every time
  between `0:42 / 10:00` and the time left, `0:42 / −9:18`. The window title
  is unchanged.

### Playback order

- Add `Loop the list` under `When a video ends` in `F5 → Playback` and at the
  end of the right-click menu's `When a video ends`: the last video is
  followed by the first, Next on the last goes to the first and Previous on
  the first to the last, for a folder, the F6 list, an Emby list and an Emby
  series' episodes. With `Repeat it` the video still repeats and only the
  manual steps wrap; with `Stop` or `Shuffle` only the manual steps change.
- Stop at either end of a local folder or the F6 list with
  `First video in the list` or `Last video in the list`, as Emby lists
  already did, while `Loop the list` is off (the default). Local steps used
  to wrap always; turn the switch on for that.
- Drop `Repeat the list` from `When a video ends`: it was `Next, then stop`
  with the list looping, and settings that chose it are read as exactly
  that. The video sets keep their own `Repeat the list`, which the switch
  does not affect.

### Folders and sorting

- Add `Each folder keeps its own sort and All videos` to `F5 → General`, off
  by default. When on, each Emby library, folder, playlist, favorites page
  and person page, and each local folder in F6, keeps the sort and
  direction last chosen in it, and a playlist whether it is in its own
  order; a folder never sorted shows the sort chosen last. Search results
  use the sort chosen last, and series and seasons the server's order.
- With the same switch, each local folder and each Emby library or folder
  page keeps its own `All videos`: only folders where it was turned on list
  every video beneath them, so going up from an expanded folder no longer
  expands its parent, and F6 and Emby no longer share the choice. With the
  switch off, F6 and Emby share one `All videos` as before.
- Keep up to 1,000 sorted folders and 1,000 expanded ones, the most recently
  chosen first, as hashes: no path, server or account is written. Turning
  the switch off keeps them for when it is turned on again.
- With the switch on, apply a sort key pressed while the browser shows no
  folder to the playing local video's folder (the F6 folder where the F6
  list holds it), and order the queue made by opening a video from
  Explorer, and the previous and next file, by the folder's own sort.
- Re-sort the F6 list when a sort is chosen in the Emby browser's Sort menu,
  as a sort key already did, so the list, its steps and Explorer's queue
  match its caption.
- Leave queues in the server's own order alone when a sort key is pressed:
  those played from a series, a season, an information page or the home
  page's shelves, a whole series fetched for an episode played from no
  list, and a playlist in its own order when the key is pressed on another
  page. Next and Previous used to follow an order no page showed.
- Sort a queue played from search results or a person's page within its
  groups (movies, series, episodes, videos, photos), as its page shows them.
- Take the server's order for a re-sorted playing list when its page comes
  back in that sort and holds every entry, so Next keeps to the order the
  page shows; a reply short of an entry is still refused.
- Ask again for an Emby page a sort key changed under the chooser of a pane
  to replace once the chooser closes; it used to stay empty until `Ctrl+E`.
  The home page, the page sorted and the chooser itself keep their places.

### Emby browsing

- Mark a video, series or season played or unplayed: `Mark played` and
  `Mark unplayed` in the browser's right-click menu, and a `✓` button on an
  information page, lit when played. The list, the information page and the
  playing queue change when the server confirms, and a series or season
  marks its episodes.
- List `Next up` (up to 12) under `Continue watching` on the home page, and
  under the libraries a `Latest in <library>` shelf of the 6 newest items in
  each movie, series, home video and mixed library. Empty shelves are not
  shown. `Next up` is asked with every reading of the home page, the latest
  shelves on opening it, on `↻` and at most every five minutes otherwise.
- Show the home page as pictures always, each shelf in its own shape, as
  Emby's own home page does: `Continue watching`, `Next up` and `Libraries`
  as 16:9 tiles showing a backdrop, the movie and series libraries' latest
  as 2:3 posters, and other libraries' latest in the shape most of their
  pictures have. The home page has no `View` button and no line repeating
  `Emby` under the title; other pages keep their `View`.
- Name the signed-in account beside the sheet's title on the home page,
  `Emby  user · server`, in place of its own line; other pages show their
  count of videos there.
- Add `Filter ▾` to a library's toolbar: `Genre`, `Year`, `Tag` and
  `Studio` submenus list the values the library has, one of each may be
  chosen together, and `Clear filters` removes them. The server filters,
  together with the sort, `Unplayed` and `♥`; a library browsed by folder
  lists the matching videos of every folder beneath it. The filter is not
  saved.
- List `Trailers` (trailer files stored with the title), `Special features`
  and `More like this` (up to 12 similar movies and series) under the cast
  on movie and series information pages. Trailers and extras play as
  episodes do; a similar title opens its information page, and `←` goes
  back through up to 16 of them. Trailers known only by an address, such as
  a YouTube link, are not listed.
- Show a season's episodes as 16:9 thumbnails on a series information page,
  with the length, played mark or progress, favorite heart and the playing
  pane's edge, the episode's number and name underneath, and `+ Add` on the
  picture. Click to play or resume; `Play from beginning` and
  `Add from beginning` are in the thumbnail's right-click menu. A series of
  one season shows no season buttons.
- Keep the browser's pictures on disk between runs in
  `%LOCALAPPDATA%\QuadDeck\cache\emby-images`, a folder per server, up to
  2 GB for all of them; past that the pictures shown least recently are
  removed. A changed picture is fetched anew, signing out keeps them, and a
  failed download is not kept. The shapes of videos whose pictures are
  stretched are kept too, so they are drawn right at once.
  `Emby pictures on disk` at the end of `F5 → General` shows what they take
  and clears them with `Clear`.
- Return with `Back` to a page as it was left, with its order, place and
  later pages, without asking the server again; changes made since (a
  favorite, a played mark, a deletion) show on it. A fixed-order list of up
  to 2,000 items last asked for more than 30 seconds earlier is refreshed in
  place afterwards, and at once when something was played or marked
  meanwhile. Up to 40,000 items are kept over all pages. A changed sort,
  filter or switch still asks again, at the place that was left.
- Land `Back` on search results, and on long lists asked for again, where
  they were left, asking at the length that was left (up to 20,000 items)
  instead of the first 300.
- Carry on, once an information page closes, with what it stopped: later
  pages, a first page still to come, or a refresh. On the home page this
  includes the libraries, latest shelves and subtitle marks.
- Skip a title deleted on a page opened over another when going `Back`, and
  take it out of the pages beneath; a played mark or favorite set on such a
  page shows on the pages `Back` returns to.
- Say a later page's failure under the list, where `Show more` was, with a
  `Retry` that asks for that page alone.
- Ask for no further pages of a long list under the chooser of a pane to
  replace, and stop chasing a playing video through a list narrowed by
  `Unplayed`, favorites or a filter it is no longer in.
- Keep the known libraries when the home page's reply cannot be read, never
  treat collections, playlists or the folders view as a movie's library,
  and remember only movie and series libraries, the oldest forgotten first.
  A large library could fill the memory and stop information pages opening
  from favorites or a person's page.
- Add up the presses of Previous and Next on an Emby video with no list (a
  restored session, an `emby://` link) while the server finds its
  neighbour, saying `Finding the next item…`, and stop at either end.
- Let an episode that ended stay where it is when, while the next one is
  found, it was dragged back, stopped or set to `Play one` or `Repeat one`.
- Ask again about subtitles for the home page's shelves on `↻` and when the
  home page is opened again.

### Settings window, browser and video sets

- Turn a setting of four or more options into a drop-down: `When a video
  ends`, `Preferred language`, `Arrangement` and `Pixel shader`.
- Write a setting's description in small text under its name, as Windows 11
  does, with its control centred beside both, and its keys as key caps after
  the name, following the keys chosen on the Keys tab.
- Show one video's card at a time on the Audio and Subtitles tabs, under a
  `Videos` header with `V1`, `V2`… in their colours to choose it. Both tabs
  share the choice, which is not saved.
- Add a `Find a setting` search box over the tabs. It lists every setting
  whose name, description, options or keys hold the text, with its place
  (`Audio › Sound › Night mode`), one per video for a video's setting; a
  result opens its tab and video and flashes the row. Keys-tab actions and
  keys are found too. Input methods work in the box only.
- Title every group in the text's colour, bold, instead of the accent.
- Tag a video's rows with its coloured `V1`… and a short name (`Sound`,
  `Volume`, `Offset`), and edge every button.
- Give the browser and F6 list the same look: a dim path with its last step
  bright, the list's count beside the title, small edged toolbar buttons
  (`←`, `↑`, `↻` and `♥` as glyphs) that fit more on a line, the list on a
  rounded card, and the playing item marked with its pane's `V1` tag.
- Drag the left edge of the docked browser or F6 list to change its width,
  from 320 to two thirds of the window; the top item stays put and a
  double-click restores a quarter of the window. The width is saved and
  shared by both.
- Title the video sets list `Video sets`, with the number of sets beside it
  (it read `Emby`). `Add what plays`, `Import…` and `Export…` share a line,
  and `When a set ends` has a line of its own whose button names the choice.
  Each set stands on a card: its name with `Play` and `⋯`, a dim line with
  its place, videos and arrangement, then each video after its coloured tag;
  the playing set's card is edged in the accent.

### Presses and clicks

- End a key box's wait on the Keys tab at a click anywhere in the settings
  window's content; a key pressed next was taken as that action's key.
- Act on the quick click after one that closed a settings drop-down, and set
  back a slider at a double-click only when the first click was pressed on
  it.
- Keep a settings slider's drag on the row and video it was pressed on, and
  set nothing once that row is gone.
- Choose the graphics card, full-screen display or audio output a list
  line or `Audio → Output` menu line named, not the one now in its place
  after a device came or went; a line whose text changed before the release
  chooses nothing.
- Ignore a press on a button whose caption changed before its release, such
  as `Show more (N)` becoming `Loading more...`, and a pressed tile on an
  information page whose title moved.
- Keep a click held while the Emby home page is asked for again, and the
  first click on the chooser of a pane to replace while its folder list
  changes; end a drag on that chooser when it goes.
- Give a double-click to what its first click was pressed on: the picture
  under a bar or title strip that the first click brought up, a pane's
  `Close` or `Skip`, the bar's fullscreen and the title strip's maximise
  act once, and a click outside a floating panel only closes it.
- Take no `Delete` in the Emby delete window until it has been up for the
  system's double-click time, half a second at least.

### Several videos

- Import a `.qdeck` dropped on the window as video sets, as a double-click
  and `Import…` do; it was opened as a video.
- Start videos dropped into an empty window from 0:00, and play them, as
  Open does; a file dropped after all videos were closed opened at the old
  clock's time.
- Clear the master A-B loop with the last video, or the only video's file.
  With F6 or Emby videos there is no shared time: `[`, `]` and `\` set and
  toggle the selected video's own A-B loop, and `Master A-B loop` is greyed.
- Keep `Skip intro` and `Skip credits` still while the bar and a pane's strip
  fade in, so a click on them no longer lands on Stop, Mute or Close.
- Move the clock, not the offset, when the only video changes speed or
  resumes from its own pause, so `Home` shows a picture at once.
- Select the video shown alone with Solo from F6 or Emby videos, so the
  keys act on it.
- Send Linked F6 and Emby videos back to the start together with `Home` or
  `R`, each to its offset.
- Put an F6 pane back to 1x before its next file opens; the sound of a pane
  that had been at 2x played an octave low.
- Start a file opened or dropped beside F6 or Emby videos at its own 0:00.
- Move a pane's offset and video set with its video when panes are swapped.
- Keep a video set's sound on the pane chosen when the next set has a video
  there, else on `V1`.
- Keep the sheet open on the face asked for when `Ctrl+O` or the bar's video
  sets button is pressed under the chooser of a pane to replace, and the
  lists' places as they were. Keep a file opened from Explorer when the Emby
  sign-in expires under that chooser, and open it in the pane that frees.
- Put a page that arrives behind another face of the sheet at its own place,
  without moving the face shown.

### Settings files

- Settings are `QCONFIG 31`: 27 adds `Loop the list` to the `playorder` line
  (a saved `Repeat the list` is read as `Next, then stop` with the loop on),
  28 the `seekbar` line, 29 the docked browser's width on the `embybrowser`
  line, 30 the `foldersorts` and `foldersort` lines, and 31 the
  `folderflats` and `folderflat` lines. 1.8.0 reads 1.7.0's `QCONFIG 26`;
  1.7.0 and earlier cannot read 1.8.0's file. Styles stay `QSTYLE 4` and
  video sets `QSETS 1`.

## 1.7.0 (2026-11-26)

This release shows HDR10 and HLG video as HDR on an HDR display and
tone-maps it on an SDR one, shows the picture subtitles of Blu-ray and DVD
rips, plays interlaced video field by field, and resumes after a pause
without decoding every video again. Emby videos open again on Emby
4.11.0.18, and an HTTPS server's certificate is now checked for the video
stream too. Settings remain `QCONFIG 26`, styles `QSTYLE 4` and video sets
`QSETS 1`, so 1.6.0 and 1.7.0 read each other's files.

### HDR video

- On a display with Windows HDR turned on, switch the output to 10-bit PQ
  while an HDR10 or HLG video is on screen, on any graphics card and
  without RTX Video HDR. HDR10 reaches the display unchanged; SDR videos
  beside it are converted at the SDR white level Windows sets for that
  display. The output returns to SDR about 2 seconds after the last HDR
  picture leaves, so playing the next episode does not switch back and
  forth.
- On an SDR display, with Windows HDR off or with the bitblt renderer,
  tone-map HDR10 and HLG to SDR. Brightness follows the BT.2390 curve from
  the video's peak down to SDR white (203 nits): shadows and midtones keep
  their level and highlights roll off instead of clipping. Colours are
  converted from BT.2020 to BT.709. The peak is the video's MaxCLL, else its
  mastering display's, else 1000 nits. Tone mapping comes before the
  shaders, Vibrance+ and the colour controls, so they work on an ordinary
  SDR picture.
- Treat HLG (ARIB STD-B67) as HDR instead of a grey SDR picture. On an HDR
  display it is shown as on a 1000-nit display (BT.2100, system gamma 1.2);
  on an SDR display it is tone-mapped with a 1000-nit peak. RTX Video HDR no
  longer applies to HLG video.
- Decode software-decoded HDR with the BT.2020 matrix (it used BT.709, which
  shifted hues) and keep its 10 bits: 10-bit and deeper HDR in 4:2:0, 4:2:2
  or 4:4:4 now reaches the graphics card's video processor as P010, like
  hardware decoding, instead of banding in dark gradients. 4:2:2 and 4:4:4
  chroma is averaged to 4:2:0. The WARP renderer has no video processor and
  stays 8-bit.
- Hand the video's HDR10 mastering display, MaxCLL and MaxFALL to Windows
  while the output is PQ (the brightest video's when several are open), and
  withdraw them after the last HDR picture. Whether Windows passes them on to
  the display for a window cannot be checked from QuadDeck.
- Decode full-range PQ and HLG video and top-left chroma (common on UHD
  Blu-ray) correctly with hardware decoding, and recognise HDR that is
  marked only in the MKV or MP4 container.
- Find an HDR display attached to another graphics card than the one
  rendering, as on a laptop whose screen is on the integrated graphics.
- Make Grayscale and Invert work on linear brightness under PQ output.
  Invert used to turn black into 10,000-nit white; it now inverts within
  the display's SDR white. Sharpen and custom shaders still work on PQ
  values.
- Warn `Dolby Vision profile 5 is not supported: the colours will be wrong`
  when a Dolby Vision video has no HDR10, HLG or SDR base layer. Its colours
  are still wrong. Profiles 7 and 8 play their base layer as before.
- Under PQ output the colour controls and output levels do not apply, as with
  RTX Video HDR before. The status line on `F5 → Video` says
  `Output: 10-bit PQ (HDR).` and where HDR video goes: `HDR video is shown
  as HDR.`, `HDR video is tone-mapped to SDR.`, or, on a card whose video
  processor cannot convert it, `HDR video is shown as SDR with approximate
  colours: this card does not convert it.`
- Not included: decoding Dolby Vision profile 5, HDR10+ dynamic metadata,
  tone mapping to the display's own peak under PQ output, and an exact
  conversion of BT.2020 SDR video.

### Picture

- Play interlaced video (TV recordings, DVDs) field by field: each field is
  shown for half a frame, so 50i moves 50 times a second instead of 25 and
  pans and scrolling text no longer judder. An interlaced frame now costs
  the graphics card four conversions instead of one, in its own pane only.
  Progressive video, and deinterlacing set to Off, are unchanged.
- Fix SDR video looking flat and grey on a Windows HDR display with RTX
  Super Resolution and 10-bit output: NVIDIA's driver wrote that output as
  PQ. A pane that Super Resolution enlarges now uses 8-bit output, and
  `QuadDeck.log` says `RTX Super Resolution on the 10-bit SDR output` once;
  other panes stay 10-bit.
- Stand an upright phone video up in the graphics card's video processor
  where it can rotate, so NVIDIA RTX Video's status indicator in the corner
  is upright too. Other pictures are still turned as they are drawn, with
  the same result. After the video processor, a custom shader sees the
  upright picture. The log says `Video processor: turns a picture itself`,
  or `does not turn a picture; the pane's draw does`.

### Subtitles

- Show the picture subtitles inside a video: Blu-ray's PGS, DVD's VobSub
  and DVB, in local files and Emby videos. Choose them from the subtitle
  menu or with `Alt+L`. They are drawn where the source placed them and
  scale with the window and zoom.
- Automatic choice is unchanged: text subtitles (embedded, files beside the
  video and Emby's) are chosen by language first, and picture subtitles only
  when no text subtitle fits. An Emby account's own default subtitle is
  followed when it is a picture subtitle.
- Picture subtitles ignore the subtitle font, size, position and box, and do
  not move up for the bar. They are decoded only while chosen, so one chosen
  during playback appears with its next line. After a seek, an MKV shows the
  line already under way; other containers, such as m2ts, show the next.
- When the subtitle canvas has the video's shape (a 1080p canvas over 1080p
  or 4K video, a DVD), it follows the picture. Otherwise, as with a 16:9
  canvas over a film stored as 1920x800, it is scaled to the picture's
  height and centred, as mpv does.
- Not shown: separate `.sup` and `.idx` files, and picture subtitles stored
  beside the file on an Emby server, which stay greyed as
  `(pictures, not shown)`. The `Sub` badge still counts text subtitles only.
- Read GBK, Big5, Shift-JIS and Korean subtitle files whose names carry no
  language on a Windows set to a Western language. Without a suffix such as
  `.chs` or `.cht`, the code pages of the preferred subtitle languages are
  tried in turn and the first that reads the whole file is used, then the
  system's. Western and Cyrillic subtitles are not misread. On a Chinese,
  Japanese or Korean Windows the system code page is still tried first.

### Playback

- Continue from the frame on screen when Play follows Pause, instead of
  seeking every video again, which with four 4K videos took a second or
  more. Only the videos you hear pick their sound up again. A full seek is
  still made when a video was paused on its own, has ended, has not started,
  is still opening or failed, when a photo is open, or when the position
  was changed while paused.
- Retry a network or share read that fails, as when a server restarts, a
  connection drops, Wi-Fi switches or a NAS goes offline: after 0.25 s,
  doubling to at most 4 s, for up to 30 s. Playback continues from the frame
  it stopped at, or from the current position if the other videos have moved
  on, and the sound from the sample it stopped at. Each retry is logged.
  Errors that a retry cannot fix, such as a damaged file or HTTP 401, 403 or
  404, are reported at once. A cached file on a NAS share whose handle was
  lost still does not recover.
- Keep the display on and the computer awake while a video plays. When the
  window is minimised only sleep is prevented. Paused, ended, closed, or with
  only photos open, Windows behaves as it normally does.
- Write the settings file on a background thread, so a slow disk no longer
  freezes the picture for seconds after a setting changes, most noticeably
  when switching Vibrance+. Several changes in a row write only the latest,
  a failed write is tried once more after 1.2 s, and closing still writes
  the final settings before QuadDeck exits.

### Audio

- Take the output latency off at the playback speed: at 2x only half of it
  was taken off before.
- On an output where the effects cannot run (more than eight channels, or a
  device that refuses them), apply volume above 100% to the output itself
  instead of ignoring it. There is no limiter of QuadDeck's after it, so
  very loud passages may distort. The Audio tab and the log say that the
  effects do not run on that output.
- Free the queued sound when the audio engine stops on an error, such as an
  unplugged device.

### Emby

- Fix `Emby: HTTP 500` for every video on Emby 4.11.0.18. The `PlaybackInfo`
  request now says what the player is: it plays any container and codec
  directly, needs nothing transcoded, and reads every subtitle format
  itself, so the server still names its default subtitle.
- Check the server's certificate for HTTPS video, photo and audio streams,
  including the connections made by seeking and reconnecting; browsing and
  signing in already did. A self-signed, expired or untrusted certificate
  now stops a video from opening, and a revocation list that cannot be
  fetched may too. `http://` servers are unaffected.
- Drop a deletion whose confirmation would open while the graphics device is
  lost; it used to leave the player disabled with no window to answer.

### Video sets and dialogs

- Reuse the check of the video sets list made within the last minute when
  every video was found. A missing file, an unknown item or a server that
  did not answer is checked again each time. A file moved within that
  minute shows as missing once the minute has passed.
- Remember which sets were tried by the set, not by its place, so moving or
  deleting sets no longer skips an untried set or tries a failed one again.
- Cut a set name longer than 120 characters without leaving half an emoji,
  which made the list impossible to save from then on.
- Accept paths longer than 260 characters in the dialogs that open videos,
  subtitles, shaders and presets, save presets, and import and export video
  sets. Past 260 characters these dialogs closed as if cancelled.

### Settings files

- No format changed: settings remain `QCONFIG 26`, styles `QSTYLE 4` and
  video sets `QSETS 1`.

## 1.6.0 (2026-11-17)

This release steps through the videos one at a time with `Tab`, gives a
video shown alone its own Fit / Fill / Stretch and zoom, adds an **Info
pages** switch to a person's page, and shows a video recorded upright on a
phone the right way up. Settings are now `QCONFIG 26` and styles `QSTYLE 4`,
which 1.5.0 and earlier cannot read, so back up `settings.qconfig` before
trying this version. Video sets remain `QSETS 1`.

### Several videos

- Press `Tab` to show the next video alone, in the order they are on screen:
  from all videos to V1, then V2, V3 and so on, and from the last back to
  V1. `Shift+Tab` goes the other way, starting from the last video. Stepping
  never returns to all videos; use `Esc` or `Shift+0` for that. Holding
  `Tab` does not run through the videos, it does nothing with one video, and
  in a text box it still belongs to the box.
- Find both keys on `F5 → Keys` under **Arrangement**, after **All videos**,
  as **Solo the next video** and **Solo the previous video**; change, clear
  or reset them there. If you had already given `Tab` or `Shift+Tab` to
  another action, it stays with that action.
- Keep Fit / Fill / Stretch and zoom separately for a video shown alone and
  for videos shown together. A video is alone when it is the only one open
  or when one of several is in Solo; whichever video that is, it uses the
  same single setting. Videos shown together still have one each. Neither
  changes the other: choose Fill alone and Fit together, and alone is still
  Fill when you come back.
- **View / zoom** in the right-click menu, and **All videos** and **Zoom
  all** on `F5 → Picture`, show and change the setting in use on screen;
  with no video open they change the one for videos shown together.
- After upgrading, a video shown alone starts with the first pane's earlier
  setting, so a single open video looks as it did. `.qstyle` files carry
  the new setting as well.

### Emby

- Use the new **Info pages** button on a person's page. Lit, which is the
  default, a title opens its information page first where its library shows
  them, as before. Turned off, a movie on any person's page plays at once
  and a series lists its seasons.
- The switch belongs to people's pages only. It does not change any
  library's own **Info pages**, so titles in a library still open their
  information pages and those still lead to a person. Favorites and
  searches across all libraries have no such button and follow each
  library's setting.

### Picture

- Show a video recorded upright on a phone the right way up. Such a file
  stores a sideways picture with a rotation mark, which QuadDeck did not
  read, so the video lay on its side. Rotations of 90°, 180° and 270° are
  now followed for local files and Emby videos alike.
- Work out the arrangement, Fit / Fill / Stretch, zoom and subtitle position
  from the upright picture, so an upright phone video is simply a tall one.
- A video whose mark also mirrors the picture is still shown as stored.
  There is no command to rotate a video by hand and no switch to turn the
  automatic rotation off.
- `QuadDeck.log` adds `turned=90` (or 180, 270) to the `Decoder setup` line
  of such a video: the clockwise angle that stands the picture upright.

### Settings files

- `QCONFIG 24` allows the two new keys on `shortcut` lines, `QCONFIG 25`
  carries `QSTYLE 4` with its new `alone` line, and `QCONFIG 26` adds the
  person page's switch to the `embybrowser` line. Files from 1.5.0 and
  earlier are read as before and keep their values.
- An earlier version that finds a `QCONFIG 26` file leaves it untouched and
  runs with its defaults.

## 1.5.0 (2026-11-10)

This release replaces saved sessions with a list of video sets, can delete a
video from the Emby server once you turn that on, loads Emby lists in full,
keeps the list beside the picture on the video you step to, and joins each
video's Linked controls into one capsule. Settings are now `QCONFIG 23`,
which 1.4.0 and earlier cannot read, so back up `settings.qconfig` before
trying this version. Styles remain `QSTYLE 3`; sessions saved by earlier
versions can no longer be opened.

### Video sets

- Replace saving and opening sessions with a list of video sets kept inside
  QuadDeck. `Ctrl+S` adds the videos playing together to the list without a
  dialog. `Ctrl+O`, the new video sets button left of full screen on the
  bar, or **Video sets** in the right-click menu opens the list on the
  right, and a set's **Play** plays the whole set.
- Keep only the videos and how they are shown: one to five local files and
  Emby items, mixed as you like, by their places, with the arrangement and
  the enlarged pane. Positions, offsets, speed and repeat are not kept; each
  video starts from its beginning and other settings stay as they are.
- While a set from the list plays, `Page Up` / `Page Down`, the media
  previous / next track keys and the bar's buttons step to the previous or
  next set as a whole, for example from four videos straight to the next
  set's three. Replacing a video by hand or adding one to an empty pane
  returns to stepping files.
- Choose what follows a set's end from the drop-down above the list: **Stop
  at its end**, **Repeat the set**, **Next, then stop** (the default),
  **Repeat the list** or **Shuffle**. Each set's **⋯** menu moves it up or
  down, renames or deletes it.
- Save the list automatically as `videosets.qsets` beside `settings.qconfig`.
  **Export…** writes it to a `.qdeck` file; **Import…**, double-clicking or
  dropping a `.qdeck` file adds its sets, skipping those already listed.
  Explorer calls `.qdeck` files **QuadDeck video sets** once **Register…**
  has been used again. A session saved by an earlier version is refused
  with a notice.
- Check every video when the list opens and say, in orange-red, when a local
  file is missing, Emby is signed out or signed in to another server, or the
  server no longer has the item or does not answer. An Emby item no longer
  found under its id is searched for by name, and a single match is kept
  under its new id.
- Skip a set whole when one of its videos cannot play, rather than playing
  it with a pane missing, and say which set and video were skipped and why.
  Previous skips backwards, every set is tried at most once, and when none
  can play a set chosen by hand leaves the picture as it was.

### Emby

- Delete a movie, episode or video from the Emby server after turning on
  **Delete videos from the Emby server** at the bottom of `F5 → General`;
  it is off by default. **Delete from server…** then follows the favorites
  item when you right-click a list row, poster, thumbnail or information
  page, and **Delete from Emby server...** follows it in a playing Emby
  video's menu. Series, seasons, folders, collections, playlists and
  libraries cannot be deleted, since that would take everything in them.
- Never delete a favorite. The server is asked again before the
  confirmation and again before deleting; an episode is kept when its series
  or season is a favorite, or when the server does not say.
- Confirm in a small window of its own, centred on the player, with the
  title and type, the video that will close, every file the server says it
  will delete and a warning that this cannot be undone. Only clicking
  **Delete** deletes, never a key; `Esc`, the close button, `Alt+F4` and
  **Cancel** cancel. Videos keep playing while it is open. Once the server
  confirms, the item leaves the lists, **Continue watching**, the information
  page and every video's queue.
- Load the rest of a library, folder, series or favorites page in the
  background after its first 300 items, 1,000 at a time and up to 20,000
  (2,000 for a person's titles), without scrolling to the end. **Shuffle**,
  **Play in order** and **Repeat the list** now reach the whole list instead
  of the items loaded so far. Random order no longer repeats items after a
  manual **Refresh**. Opening a library of several thousand videos now takes
  a few dozen requests.
- Leave **Posters** out of home video and photo libraries, their folders and
  searches in them; where Posters was chosen they show **Thumbnails**.

### Lists and the playing video

- Mark the folders a playing video is in, at every level, in that video's
  colour, with a scrollbar mark that scrolls to the folder. In Emby the
  video's folder, season and series are marked at once and the folders and
  library above them once the server has said; collections and playlists
  are not marked. With several videos in one folder it takes the colour of
  the first.
- Keep a docked F6 list or Emby browser on the video you step to with
  `Page Up` / `Page Down`, the bar's or media previous / next buttons or the
  right-click menu: its row, or the row of its folder, season or series,
  scrolls to the middle of the list. A step to the next video at the end of
  one follows only while the row that was playing is in view, and scrolling
  or clicking the list stops the following.

### Controls and windows

- Join each video's buttons into one capsule from the left in Linked mode:
  tag, pause and time, then sound, subtitles, repeat, Solo and close. The
  time keeps its width so the buttons do not move while it counts. The
  volume slider stands upright above the sound button in the video's colour
  and stays within its picture. The row to the right of the capsule is
  picture: click, double-click and drag work there. The same single capsule
  is used in Independent mode when a pane is too short for its seek bar.
- Double-click the picture of the only video to pause or resume it, as
  `Space` does. With two or more videos a double-click still enters and
  leaves Solo.
- Stop a drag on a single picture from moving the window; drag the title
  strip instead. In a window the title strip now stays while the pointer
  rests on it, with the pointer shown. Buttons covered by another window no
  longer light, keep the bars visible or show their tips.
- Move **Decoder** from the Playback tab to `F5 → Video`, under **Graphics
  card**. It is dimmed, and every video decodes in software, on the WARP
  renderer or when QuadDeck falls back to WARP, where choosing Hardware used
  to stop videos opening.
- Show the explanation of a dimmed settings row when the pointer rests on
  it, and set choices that wrap below their label at the right of the row.

### Text boxes

- Right-click the Emby search box, the sign-in boxes, a video set's name
  box or a number box in the settings window for **Cut**, **Copy**,
  **Paste**, **Delete** and **Select all**, as in Windows' own boxes. The
  password box never offers Cut or Copy.
- Drop the line breaks at either end of pasted text: a password copied with
  a trailing line break used to fail to sign in. Pasting with nothing to
  paste no longer clears the selection, and a character such as an emoji is
  pasted whole or not at all.

Deleting from the Emby server has been tried by hand on a test server. The
other new controls have been built and packaged but not yet exercised by
hand in the running player; live Emby lists, input methods and real media
remain unverified.

## 1.4.0 (2026-10-28)

This release moves settings into a window of their own, lets you choose
keyboard shortcuts, adds audio output, sound and video output settings, and
fixes crashes and stalls on damaged or unusual media. Settings are now
`QCONFIG 22`, which 1.3.0 and earlier cannot read, so back up
`settings.qconfig` before trying this version. Sessions and styles remain
`QDECK 6` and `QSTYLE 3`.

### Settings and keys

- Open settings in a window of their own with `F5` or **Settings...**,
  instead of a sheet over the right of the picture. Its tabs form a column
  down the left with an icon each; the chosen tab's rows scroll beside them.
  The window belongs to the player: it stays above it, minimises and closes
  with it and has no taskbar button. It first opens landscape in the middle
  of the player; drag its caption or the tab's title to move it and its
  edges to resize it, and it returns where it was left for the rest of the
  run. `F5`, `Esc`, its close button or `Alt+F4` put it away. Playback keys
  still reach the player while it has the keyboard.
- Keep the right-hand sheet for the Emby browser and the F6 folder list
  only; its **‹ Settings** switch is gone. Signing out of Emby, or a sign-in
  that expires, closes the browser's sheet.
- Group each tab's rows on rounded cards, as Windows 11 Settings does, with
  headings above the cards and hints under the rows they explain. Size
  choices and buttons to their text and set them at the right of their row;
  a choice that does not fit wraps into an even grid below its name.
- Draw the settings window, browser, menus, drop-downs, sync panel, bottom
  bar and control strips in one palette: the same buttons, chosen segments,
  40 × 20 switches, boxes, dividers, scrollbars and corners. The settings
  window has the player's caption strip, with a square close button.
- Choose keyboard shortcuts on the new **Keys** tab: up to two keys for each
  action, grouped by Playback, Volume and audio, Files and lists, Subtitles,
  Arrangement, Picture colour and Window. Click a key box and press the new
  key, with `Ctrl`, `Alt` or `Shift` if wanted; **Clear this key**, **Default
  keys** and **Reset all keys to the defaults** undo changes. A key does one
  thing, so taking it from another action says which one lost it. Windows'
  own combinations, lone modifiers, lock, input-method and media keys cannot
  be assigned. Menus and tooltips show the current keys. `Ctrl` is now part
  of a key: `Ctrl+Space`, `Ctrl+M` and similar no longer act as the key
  without it.
- Add default keys for the six arrangements (`Alt+1`–`Alt+6`), for sorting
  by release date, last played and last updated (`Ctrl+1`, `Ctrl+2`,
  `Ctrl+3`), and for showing one video alone (`Shift+1`–`Shift+5`) or all
  videos again (`Shift+0`). A key you had already given to another action
  stays with it.
- Turn off the input method outside the Emby search box and the server and
  user-name fields, so letter shortcuts work while a Chinese or other input
  method is active, and the Keys tab can take letter keys.

### Multi-video controls

- Add a sync button beside the arrangement button with two or more videos.
  Its panel switches **Linked** / **Independent** seek bars and has a row for
  each video: offset steps of 0.1 s and 1 s, the current offset, a repeat
  switch, and the mouse wheel for 0.1 s steps; **Reset all offsets** (`0`) is
  at the bottom. Videos keep playing while it is open.
- Leave the per-video seek bars out in Linked mode and seek with the bottom
  bar, which marks where each shorter video ends in its colour. A Linked
  strip is two rounded capsules, and the "All · linked" label is gone.
- Keep each F6 or Emby video's offset in Linked mode: seeking, the arrow
  keys and Stop place every video at the shared time plus its own offset,
  and a negative offset still waits. Changing one video's offset moves only
  that video. Repeat Linked F6 and Emby videos together: those that end
  first hold their last frame until the last one ends, then all restart with
  their offsets.
- Switch straight from one video shown alone to another with
  `Shift+1`–`Shift+5`, or with the new **All videos** and **V1**…**V5**
  buttons in the **All** capsule and the Linked bar; press the same key, or
  **All videos**, to show every video again.
- Show each video's place in its list in the window title, for example
  `Name  (3/48)`, and the number of videos on each Emby browser page.

### Audio

- Choose the audio output under **Audio → Output**, `F5 → Audio` or
  `Ctrl+Shift+A`. **Windows default** follows Windows' choice; an unplugged
  device falls back to the default with a notice and is used again when it
  returns. Every video's sound continues at the picture's position, and the
  audio engine restarts by itself after an error.
- Add **Speakers** (Stereo or every speaker of the device), a **Volume can
  reach** limit from 100% to 200%, a sound delay for every video and for each
  one (`Shift+,` / `Shift+.` / `Shift+/`, 50 ms steps), **Keep pitch at other
  speeds** (on by default), and a **Preferred audio language**.
- Add effects for the whole mix: a 10-band equalizer with preamp, 18 presets
  and vertical faders; loudness normalisation; night mode; swapped, mono,
  left-only or right-only channels and voice removal; voice emphasis;
  headphone crossfeed and stereo widening. `Alt+A` steps the audio track, and
  `Shift+E`, `Shift+N`, `Shift+D`, `Shift+T`, `Shift+V` and `Shift+A` switch
  the effects.
- Rebuild the Audio tab around drop-down lists that open below their box,
  as Windows combo boxes do, and a spin box for the volume limit.
- Follow audio timestamps by resampling slightly instead of cutting or
  repeating samples, which removes the clicks some MKV and MP4 files had.
  Learn files whose timestamps run at another rate, ignore a single stray
  timestamp, catch up a lasting shift slowly, and fill a real gap with
  silence. The log records each correction.
- Replace the limiter with one that looks 5 ms ahead and lowers the gain
  smoothly, so loud passages above 100% volume no longer clip.
- Rebuild the resampler when a track changes channel layout, sample format
  or rate, such as a broadcast recording switching between 5.1 and 2.0;
  switching from 5.1 to 2.0 used to crash.
- Stop the equalizer and loudness normalisation from releasing a stored
  thump or click when a band or the normaliser is switched back on.
- Tick a newly chosen audio track at once in the menu of a video that is not
  being heard.

### Video output

- Add a **Video** tab and a **Video** submenu: the renderer (Direct3D 11,
  Direct3D 11 with bitblt for older capture tools, or WARP on the CPU), the
  graphics card, the display used for full screen, 8-bit or 10-bit output,
  deinterlacing, the scaler for enlarged pictures (Bilinear, Bicubic, Lanczos
  or Nearest neighbour), PC or TV levels, and brightness, contrast,
  saturation, hue and gamma. The colour keys follow PotPlayer: `W` / `E`,
  `Shift+R` / `T`, `Y` / `Shift+U`, `I` / `Shift+O`, and `Q` to reset.
- Open on WARP when no graphics card can make a device, as in a virtual
  machine, with only the Microsoft Basic Display Adapter or while a driver
  is being installed, and say so; a device without video support decodes in
  software instead of failing.
- Show anamorphic video at its display aspect ratio, including 16:9 DVDs
  and 1440 × 1080 HDV, following the container's aspect first and then each
  frame's.
- Skip a damaged video or audio packet instead of stopping the video, and
  continue after a damaged stretch when opening, resuming or seeking into
  it. The log summarises the decode errors passed over.
- Draw PotPlayer and MPC shaders whose `main()` reads only `TEXCOORD0` (or
  another coordinate) correctly instead of as one flat colour; a shader the
  vertex stage cannot feed is refused with a message naming what it reads.

### Emby and browsing

- Make the browsers' filters toolbar buttons that switch at once:
  **Unplayed**, **All videos** and **Info pages**, plus **♥ Favorites**,
  which lists the current page's favorites, including those in subfolders.
  The F6 list's view is a **Thumbnails** button.
- Search the current library, folder, series or season when searching from
  it, with **In *folder*** / **Every library** under the search box.
- Draw thumbnails of non-square-pixel videos, such as portrait phone videos,
  in their real shape.
- List a local folder that contains a broken link, skipping the link.
- Keep the viewer's audio track, subtitle and delays when videos reopen
  after a decoder, renderer or graphics-card change.
- Do not overwrite `settings.qconfig` with defaults when the window could
  not be created at start.

The new controls have been built and packaged but not yet exercised by hand
in the running player. Real-media playback, live Emby, input methods,
physical audio devices, HDR and display-transition acceptance remain
unverified.

## 1.3.0 (2026-10-20)

This release organises multi-video controls around each video, draws every
menu inside the window and extends the F6 folder list. Settings are now
`QCONFIG 15`, which 1.2.0 and earlier cannot read, so back up
`settings.qconfig` before trying this version. Sessions and styles remain
`QDECK 6` and `QSTYLE 3`.

### Multi-video controls

- Give each video a control strip along its bottom edge: its seek bar, a
  coloured tag that opens its menu, pause and time on the left, and volume,
  sound, subtitles, repeat, Solo and close on the right. Tags show on every
  pane while the pointer moves; the rest of the strip shows over the hovered
  pane and stays up while in use. Narrow panes drop controls in a fixed order,
  and subtitles rise above the strip.
- Give each video its own subtitle switch: on its strip, in its rows of the
  Subtitles settings page, and `Alt+H` for the video last under the pointer.
  The switches are saved and follow videos when panes are swapped; an older
  settings file's single switch applies to every video. The bottom bar's
  subtitle button remains only for a single video.
- Replace the bottom bar with a centred **All** capsule (play, stop, master
  volume, arrangement and fullscreen) when several videos have no shared
  timeline. It stays centred beside a docked browser, appears when the pointer
  reaches it, and lifts the subtitles of the panes beneath it.
- Colour each video by position (V1 blue, V2 orange, V3 green, V4 purple, V5
  pink) across its tag, seek and volume bars, lit buttons, outlines, menus,
  settings rows and its playing marks in the F6 and Emby lists. A single video
  keeps the accent blue.

### Menus

- Draw the right-click, subtitle and arrangement menus and the browser's
  drop-downs inside the window, with submenus, keyboard navigation and
  scrolling in short windows. A browser opened from the right edge no longer
  closes while the pointer is over a menu, the system menu or an input-method
  candidate list.
- Remove the Ascending / Descending row from the Sort menus; choosing the
  checked order again reverses it, as its shortcut does.

### Browsing and opening

- Let the F6 list open subfolders and go back with **↑ Up**, leaving out
  hidden and system folders, and list **All videos** under a folder in one
  list (up to 5,000 videos and 16 levels), sharing the Emby browser's
  Folders / All videos choice. Previous / next follow the expanded list.
- Mark playing videos on the F6 and Emby list scrollbars; clicking a mark
  scrolls that video to the middle of the list. An Emby list keeps loading
  pages until a video played from that list appears.
- Add an **Open file** button to the empty window and **Open file...** to its
  right-click menu. Videos opened into an empty window with `O` now start
  playing together from the beginning.
- Keep fades running in an empty window, where a closed settings sheet or
  Emby browser stayed drawn. Every fade runs on one clock that showing or
  hiding the controls no longer restarts.

### Keyboard

- Change the master volume by 5% with `↑` / `↓`, unmuting on `↑`. Step videos
  with the media previous / next track keys as with `Page Up` / `Page Down`,
  which now also work for a single video the pointer has not visited.
- Pass application-command keys to Windows' default handling, so media and
  volume keys keep working while QuadDeck is in front.

The new controls, menus and keys have not yet been exercised by hand in the
running player. Real-media playback, live Emby, input methods, physical media
keys, NAS interruption, physical audio, HDR and display-transition acceptance
remain unverified.

## 1.2.0 (2026-10-15)

This release simplifies playback controls and expands Emby browsing. Existing
settings, sessions and styles remain compatible with 1.1.0: the formats are
still `QCONFIG 14`, `QDECK 6` and `QSTYLE 3`.

### Emby and browsing

- Move Emby sign-in into the sheet with shared text editing, keyboard navigation
  and input-method handling for the server and user-name fields. Keep failures
  on the form, mask the password and clear it after successful sign-in.
- Add cast portraits and person pages with biography and grouped titles
  across libraries, preserving navigation back to the original information page.
- Use compact browsing menus, Play/Add split buttons, expandable technical
  details and thumbnail replacement rows. Distinguish failed lists from empty
  lists and offer Retry. Local folders offer List and Thumbnails.
- Add an empty-window Open Emby button while signed in.

### Playback controls

- Reveal each pane's seek bar near its lower edge. Hide shared time and seeking
  for all multi-video Independent groups; preserve Linked alignment and offsets.
- Remove the bottom menu/settings buttons and the lone video's corner pill,
  Repeat and Close chips. Keep right-click actions, F5 and mute/pause recovery.
  Show only V1-V5 on multi-pane pills and align single-video Repeat with its end policy.

### Subtitles and settings

- Turn the subtitle button into a left-click visibility switch with a right-click
  track menu. Retain track selection while hidden and show a newly selected track.
- List loaded panes in settings, group per-pane audio controls and show mixed
  view/zoom values.

Real-media playback, live Emby, input methods, NAS interruption, physical audio, HDR and
display-transition acceptance remain unverified.

## 1.1.0 (2026-10-14)

This release adds Emby favorites and in-browser search, improves playback and
audio coordination, and hardens settings, subtitle handling and packaging.
Existing settings, sessions and style formats remain compatible with 1.0.0.

### Emby and browsing

- Add a Favorites page across libraries, heart markers, and server-confirmed favorite / unfavorite actions on information pages, browser items and playing panes. Playback from Favorites follows that list's queue.
- Replace the search dialog with a search box inside the browser. `Ctrl+F` opens it from any browser page; a 450 ms pause or `Enter` starts a search across libraries. Support input methods, selection, clipboard and word editing, clear, focus-aware `Esc`, and grouped results with counts. New searches discard superseded queued requests.
- Report failed and partially failed searches instead of treating failures as empty results. Parse large list replies off the window thread, limit them to 32 MiB, and avoid rebuilding unchanged lists. Limit subtitle-marker requests to two batches at once and prioritise Stopped reports during shutdown.
- Keep browser and F6 navigation at the top while scrolling. Reuse row layout and text measurements, fill only nearby rows, and separate local-thumbnail requests from Emby pictures. Reject oversized images before decoding, downscale to the requested width and limit retained decoded pictures.
- Read sibling folders in the background for manual-file previous / next and end-of-file actions. Expire pending manual steps after 1.5 seconds. Refresh duration and subtitle markers when files change or a previous metadata read failed.

### Playback, audio and interface

- Retain the last picture during seeking until the new frame arrives, without allowing it to satisfy the exact-seek barrier. Align single F6 arrow-key seeking with its bottom bar.
- Correct lost wakeups when stopping decode or cache workers. Retire blocked sources in the background, with at most four closes at once; device recovery and application shutdown still wait for remaining closes. Bound local-thumbnail shutdown and let queued external video opens proceed after a subtitle-folder lookup has held them for ten seconds.
- Wait for GPU frame completion with a fence, falling back to a high-resolution timer. Reuse software conversion buffers, reject incomplete pixel buffers, and avoid needless decoder wakeups. Minimising skips rendering without changing the last useful layout or stopping playback policy.
- Align newly started audio with the running video clock and output latency, use the video's origin for audio timestamps, and re-aim a pane whose audio drift exceeds the correction range. Log start error and drift for every selected audio pane. A lone remaining video muted only by `+Add` receives audio when the heard pane closes; explicit mutes remain in force.
- Keep a manually paused lone video held past the end of its running clock. Seeking away from a browser video's end hold resumes it, while explicit pane pauses remain paused. Preserve a negative-offset pane's scheduled start when changing speed, and explain when a saved Repeat choice cannot apply.
- Show the title strip in full screen, simplify hover controls for a lone video, and fade selection and audio borders with pane controls. Keep Vibrance+ sliders visible only while that shader is selected. Quick repeated clicks work on steppers and rails; toggle keys act once while held. A closing sheet stops intercepting input immediately, and a covered window edge no longer opens the browser.
- Retry failed device recovery with backoff instead of giving up, refresh display information after Windows HDR changes, and continue at the old size while retrying a failed swap-chain resize. Keep an unavailable custom shader's saved path and show its fallback status; preserve native shader ternary expressions and switch labels during compatibility translation.

### Subtitles, security and privacy

- Keep mostly valid BOM-marked UTF-8 subtitles readable after a stray invalid byte; accept CR-only SRT line endings and missing blank separators without stray cue numbers. Recognise drawing-only ASS events and case-insensitive event fields. Use the video's actual conversion matrix for subtitle colours.
- Decode and parse downloaded subtitles off the window thread with the same 16 MiB limit as local files. Show unreadable / oversized files distinctly and skip failed files during automatic selection. Bind subtitle and audio-track menu actions to the media that opened the menu, including after pane swaps.
- Reject redirects and secondary demuxer resources on authenticated Emby media inputs, including seek and reconnect requests. A silent HTTP connection times out after 15 seconds and uses the bounded reconnect path.
- Bound embedded-subtitle retention across a source and use linear scanning for malformed subtitle markup, avoiding unbounded deduplication and repeated suffix scans.
- Sanitize identified build-path strings only in staged binaries, then check the final archive. Original build outputs and dependency installations are retained. Review the final source and package before distribution; packaging checks do not establish an exhaustive privacy audit.

### Settings, diagnostics and packaging

- Preserve newer-format settings unchanged and disable saving for that run. Back up other unreadable settings as `settings.qconfig.unreadable` before saving defaults; do not save if the backup fails. Formats remain `QCONFIG 14`, `QDECK 6` and `QSTYLE 3`.
- Rotate a full log to `QuadDeck.1.log`. Hang reports write raw module-offset stacks before symbol resolution and avoid loader-lock-dependent unwinding. Startup logs identify the version, commit, configuration, link timestamp and matching PDB; network clients send only the application version.
- Reset performance accounting across pauses and source replacements. Record unavailable audio output and audio-engine failures; automatic audio-device recovery is not included.
- Stage and validate a package before replacing it, preserve the previous package when it cannot be moved, and retain both local logs outside the ZIP.

Build and package checks do not establish manual playback, service, input,
audio or display acceptance.

## 1.0.0 (2026-10-08, initial public release)

### Playback and synchronisation

- Native Windows C++20 player using FFmpeg, Direct3D 11 / D3D11VA and XAudio2, with up to five videos in one window.
- Each pane has its own seek bar, signed Offset, speed, pause, volume, mute, whole-file repeat and A-B loop. Multiple audio outputs can be mixed, with automatic handoff when the current audio source ends.
- For ordinary video groups, `Linked` seeks along the master timeline while preserving each pane's Offset and speed mapping; `Independent` moves only the selected pane. Synchronised playback, master-loop wrapping and joint restart use an exact-seek barrier, resuming together after all target frames are ready.
- Timeline drags and arrow keys can show a nearby keyframe first, then decode silently to the exact target while hiding intermediate dependency frames. A single video defaults to keyframe seeking, which can be disabled under `F5 → Playback`.
- Video targets are selected by timestamp intervals. Audio seeking retains samples after the target and accounts for resampling delay. MKV audio uses the video index to avoid reading sequentially from the beginning to the target.
- Videos added pane by pane from F6 / Emby retain their own queues, resume positions and end-of-file rules. Selecting `Linked` does not seek immediately; the next seek aligns them to the selected media time. Multiple `Independent` panes do not show a misleading total duration or total seek bar.
- Windows shares and mapped network drives use in-memory read-ahead by default to absorb short read slowdowns. Local files bypass this cache, and no cache files are written to the NAS.

### Interface and picture

- Six dynamic layouts divide space by video count and aspect ratio, with Solo, drag-to-swap, a focus pane in three- or five-video layouts, and per-pane Fit / Fill / Stretch and zoom.
- The bottom bar, pane seek bars, notices, title area and settings sheet are drawn over the video and hide automatically. `U` pins the bar; `Alt+Enter` toggles full screen.
- The `F5` settings sheet has five tabs: `Playback`, `Audio`, `Subtitles`, `Picture` and `General`. The title area's `Emby ›` / `‹ Settings` switch moves between the browser and settings.
- With two or more videos, the bottom bar offers an arrangement button and the context menu offers `Arrangement` and `Seek bars`. Narrow windows fold controls away while preserving access to essential actions.
- Auto, Hardware and Software decoding are available. Built-in shaders include Normal, Sharpen, Grayscale, Invert and Smart Vibrance Plus, with four live parameters for the latter. PotPlayer-style `.txt` and modern `.hlsl` pixel shaders can also be loaded.
- NVIDIA RTX Video Super Resolution and RTX Video HDR are available when the hardware, driver and display settings allow them. Vibrance+ uses its HDR algorithm when RTX HDR is active.
- The application declares Per-Monitor V2 DPI awareness. Layout behaviour when moving between displays with different scaling still needs hardware validation.

### Local lists and Emby

- `F6` browses the current local video's folder, showing duration, size, thumbnails and text-subtitle markers, with name, size, date, duration and random sorting.
- A normal click replaces the explicitly selected pane; `+Add` adds a muted video to an empty pane. When all five panes are occupied, a replacement chooser appears. Each pane follows its own list for previous, next and end-of-file actions.
- `Ctrl+E` opens Emby, supporting libraries, folders, series, playlists, search and Continue Watching, with list, poster and thumbnail views, sorting, filtering and refresh.
- Movies and series can show information pages, backdrops, metadata and season / episode selection, enabled per library. Reopening a random list preserves its order; an explicit refresh or random-sort selection can reshuffle it.
- Emby and local videos can play together. Each Emby pane independently manages pause, position, resume, queue and playback progress reporting. Windows DPAPI encrypts the stored sign-in token.
- Emby uses direct playback without transcoding. Items that cannot play directly produce a notice.

### Subtitles and Explorer

- Subtitle sources include same-named sidecar files, manual file selection, text tracks inside containers and Emby subtitles. Automatic selection follows language and server preferences; manual selection takes priority.
- ASS / SSA uses libass for script styles, positioning, fonts, animation and effects, including fonts attached to MKV files. libass also renders SRT / WebVTT and other plain-text subtitles.
- Embedded subtitles in directly played Emby containers are read with the video; external subtitles are fetched separately, so extracting embedded subtitles does not block sidecar requests. The `Sub` marker in F6 and Emby lists indicates displayable text subtitles.
- Subtitle switching, delay, size and bottom-position adjustment are supported. Content explicitly positioned by the script retains its position. Graphic subtitles such as PGS and VobSub are not displayed.
- `F5 → General → Register…` registers video and subtitle file types for the current Windows user. The user chooses the default application in Windows.
- Explorer file opens are forwarded to the existing window in the same user session. An empty window forms a video group; an occupied window adds muted videos to empty panes; a full window offers a replacement choice.
- Opening a subtitle from Explorer first tries to match a same-named video in the same folder. An empty window can open that neighbouring video with the subtitle.

### Persistence and compatibility

- `.qdeck` stores sessions and video paths; `.qstyle` stores visual presets without video paths; `%LOCALAPPDATA%\QuadDeck\settings.qconfig` automatically stores application settings.
- Current formats are `QDECK 6`, `QSTYLE 3` and `QCONFIG 14`. Readers accept the earlier versions of each format. These file-format versions are maintained separately from application version 1.0.0.
- Importing older settings resets the subtitle position to the current relative-lift default while retaining other valid subtitle settings. Older applications may not read newer formats; back up settings and sessions before switching application versions.
- Saves write and flush a complete temporary file in the same directory before replacing the destination, preserving the original file on failure. Reads validate UTF-8, accept a BOM and limit document size; repeated settings adjustments are coalesced into one write.
- Close the running application normally before upgrading. File associations can be registered again after changing the EXE location. See [README.md](README.md#upgrading-and-building) for installation, build and compatibility instructions.

### Build, licensing and validation scope

- Builds use MSVC, CMake and vcpkg. `vcpkg.json` pins the dependency baseline, and a Windows GitHub Actions build workflow is provided.
- `scripts/build-windows.ps1` builds the application and creates the package. The archive includes the EXE, required DLLs, documentation, example shaders and dependency licences, excluding logs, PDB files and personal configuration.
- The project uses GPL-3.0. See [README.md](README.md#licence) for the Smart Vibrance Plus algorithm's attribution and third-party dependency licences.
- Logs contain playback diagnostics and thread information when the window thread stops responding for an extended period. A PDB beside a local build supplies function names and line numbers. Logs may contain media paths; review them before sharing.
