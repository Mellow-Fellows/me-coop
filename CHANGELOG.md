# Changelog

What changed in each ME-Coop release, for players, newest first. Each release's notes on GitHub are its section here.

## 1.0.3 (2026-12-30)

If someone's PC takes long to load, the others now wait for them. This update also brings gamepad improvements, especially when you use one while controlling a
squadmate, and consistent colors for each player in menus and interactions. **Everyone you play with needs to update to 1.0.3.** Players on an older version can't
join a 1.0.3 game, or the other way round.

**New**

- Each player now has their own color for cursors and menu highlights, and sees it on their own screen too.
- The other players' cursors are now a bit smaller, so you don't lose track of your own.
- When you create a career together, everyone now sees the same options, including subtitles and autosave.
- The tutorial messages for the inventory, squad screen and decryption now show for everyone, not just the host.
- Slow to load? The others now wait up to two minutes for you, with a countdown for the last 60 seconds.
- If you do get dropped while loading, your game now tells you right away.
- On a gamepad, you can now switch weapons as a squadmate: hold LB for the weapon wheel, tap LB for your last weapon. LT now draws your weapon if it's put away.
- On a keyboard, X (last weapon) and drawing your weapon with the right mouse button now work as a squadmate too.
- The minefield on Asteroid X57 now beeps when you get close to a mine yourself, not when Shepard does.

**Fixes while playing**

- When someone gets knocked over, everyone now sees it happen.
- You now see the other players switch weapons as they do it, with the proper animation.
- The mines on Asteroid X57 now stay active when another player walks in before Shepard.
- Fixed a rare case where talking to someone while people nearby were still chatting could put your games out of sync.
- "Talk" now only shows up if you can really talk to someone (cosmetic fix).
- A squadmate's AI can use its powers again if their player leaves while they're knocked down.

**Loading screens and menus**

- Loading screens now stay up until the level is ready, and show who you're really waiting for. You'll also see fewer of them after your games went out of sync.
- Shared menus no longer lag behind when the host runs at a much higher frame rate.
- Cursors now point at the right place if your screens have different aspect ratios.
- Fixed a rare case where the other players' arrows were missing from the conversation wheel after loading a save.
- The gamepad buttons in our messages now sit level with the text.

## 1.0.2 (2026-12-27)

Every player can now start conversations, disarm the bombs on Eden Prime and set off mines, plus fixes for a crash and a freeze. **Everyone you play with needs to
update to 1.0.2.** Players on an older version can't join a 1.0.2 game, or the other way round.

**New for every player**

- Every player can now start conversations. Shepard does the talking and has to be close by. You need a squadmate of your own for this, so it doesn't work while you
  only watch Shepard.
- Every player can now disarm the bombs on Eden Prime, and only the player doing it sees the display.
- The minefield on Asteroid X57 (Bring Down the Sky) now works for every player: you see your own distance to the mines, and each of you can set them off.
  Known issue: the warning beep still comes from Shepard, so you may not hear it if you're far away from them.
- When someone else has paused the game or is away, you can now leave the session with the menu key.
- Entrances and exits that lead to a loading screen now need Shepard close by, so nobody pulls the others away by accident. Normal doors and lifts work as before.

**Crashes and freezes**

- Fixed a crash that could happen when joining from the main menu if you had already finished the game with one of your characters.
- With three players, the game no longer gets stuck when two of you fall behind at the same time.
- On Linux, fixed a rare case of the game hanging while it starts.

**Fixes while playing**

- Fixed your games sometimes going out of sync when the story kills Shepard, for example in a minefield.
- Fixed your games briefly going out of sync near the end of the story.
- If your games go out of sync and everything matches again once you reach the next area, the message now usually goes away
  there, without another loading screen.
- Fixed the story sometimes stopping for the other players right after a new area loaded.
- Characters in cutscenes now stay in the right place on every player's screen.
- Fixed the Mako's crosshair staying hidden for the whole ride if you were sprinting when another player got in.
- You no longer see a crosshair while you only watch Shepard.
- If your own credits finish before the host's, the game now tells you who it's waiting for.

**Menus**

- You can now type a ":" in the address when joining over a LAN, for example to add a port.
- Fixed a few small problems in the co-op menus, such as an old error message staying on the join page.
- If ME-Coop can't start, for example after a game update, a message now tells you.

## 1.0.1 (2026-12-22)

Fixes for problems found in the first days after release. **Everyone you play with needs to update to 1.0.1.** Players on
1.0.0 can't join a 1.0.1 game, or the other way round.

**Playing together**

- Fixed a few situations where your games could go out of sync, for example sometimes when arriving on the Citadel, or after
  cancelling a bomb's defusal on Eden Prime.
- Fixed creating a new Shepard together sometimes failing when a friend's PC is slower than the host's.
- Fixed joining sometimes getting stuck when a player's internet connection is unstable.
- While the host's game is loading, friends now see that it's loading. Before, it looked as if the host had lost the connection.

**Inviting friends**

- The lobby always has an Invite Player button now. Its page shows who has already joined, and you get a message when someone
  joins.
- You can now see when your invite code is still being created.

**Conversations, movies and credits**

- Fixed a rare case where a conversation could freeze shortly after loading a save.
- Fixed a friend's game getting stuck on the Normandy after a story scene late in the game.
- Friends who lose the connection during a movie and rejoin no longer miss the movies after it.
- The end credits now play for everyone. The host can skip them.

**Looks and stability**

- Sprinting now looks right on every player's screen.
- Fixed a rare crash when a session ended or a squadmate changed between a player and the game.

## 1.0.0 (2026-12-20)

The first public release. ME-Coop lets you play the Mass Effect 1 story (Legendary Edition) together with one or two friends:
the host plays Shepard, and each friend takes over a squadmate of their own whenever one is in the squad.

- **The whole of Mass Effect 1**, from the Normandy's first briefing to the end credits, playable in co-op.
- **Two or three players**, on Steam or the EA app, mixed as you like; over the internet by swapping two codes, or on a LAN.
- **Your own game, your own controls:** everyone plays in their own copy of the game, with its own HUD and menus, on mouse and
  keyboard or a gamepad (gamepad support is new: tell us how it plays).
- **Fights together:** each friend moves, aims, shoots and uses powers with their squadmate; the Mako has a driver, a gunner
  and, with three, a passenger.
- **The story stays the game's:** conversations and cutscenes play for everyone at once, and you agree on the reply together.
  No dialogue or plot is changed.
- **Shared screens:** the inventory, shops, the galaxy map, the journal and the codex are shared, with everyone's pointer
  shown.
- **Saves are the host's:** a friend joins from the host's game, and a friend's own saves stay untouched.
- **A new career together:** everyone joins in the host's character creation, and the story starts when all are ready.
- Every text of ours in the game's eight languages.
