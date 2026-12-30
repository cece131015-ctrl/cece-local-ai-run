# 📜 Changelog

Newest first. Back to the [README](../README.md). (Entries before 4.10 are kept in Spanish, as they were written.)

## ⏱ 6.11.0: what's already read isn't read again

A «hello» could take 44 seconds: 12 starting the add-ons one after another, 8 opening the model, 23 reading two thousand words of instructions that are always the same, and 1 writing. And every message, title and note read
the whole conversation again, because the first line (how much to think) changed.

- **📌 The instructions are read once.** What never changes (the instructions and the tools) now goes first, and Cece Gigant Model Fast Motor keeps it on the disk already read. A new chat only reads what's yours, also after closing Cece.
- **💬 Each chat, where it was.** When you leave a chat for another, or it's quiet for a while, what the model has read of it is kept too: coming back doesn't read it again. Deleting the chat deletes it, and asking Cece to forget something
  deletes them all. Up to about 5 GB; `cece settings recordar-leido no` turns it off.
- **🏷 The title and the notes** no longer make the model read the whole chat again.
- **📚 It reads more than twice as fast.** Reading, the graphics card did its sums one by one, and always for 64 words per expert even if only five went to it. Now it does the ones there are and, on cards that have them (every
  RTX, many Radeon), with the units made for multiplying matrices: those steps take a third to a quarter of the time. When a model opens, the new programs are tried with its own weights and only stay if they give the same result
  and take less. Choosing which experts read each word uses every core, too.
- **💾 The disk, up to four times faster on Windows.** Cece's fast engine has the model's file mapped in memory, and with that Windows was serving its reads one at a time: 0.8 GB a second from an SSD that gives 4. Read another way, and from
  several threads, it's 2 to 3.5. It's felt in the first answer and whenever the experts don't all fit in the RAM.
- **🚪 A model opens in half the time.** Hundreds of small matrices were prepared on a single core; now they're shared out, and what comes next is fetched from the disk meanwhile.
- **🔥 The graphics card fills up before reading,** in one go, instead of little by little while it answers.
- **🔌 The add-ons of others** start behind and all at once. The first time only, a new one is waited for.
- **⚡ The model opens as soon as you start typing,** not when you press Enter (`cece settings adelantar no` turns it off).
- **🐛 Fixed:** in Cece Gigant Model Fast Motor, a tool the model asked for in JSON was lost. The speed shown under a long answer counted the time spent reading. And on Windows, if the engine closed by itself, its log could be lost.

Measured on that computer (RTX 5060 Laptop, 16 GB of RAM with 5 to 6 free, Qwen4 35B `IQ2_XS`, 65,536 of context), with 2,100 words nobody had read before:

| | 6.10.0 | 6.11.0 |
|---|---|---|
| Reading, once the model is running | 291 words a second | 640 |
| Opening the model | 10 seconds | 5.4 |
| The first thing it reads, just opened | 16 to 18 seconds | 7.5 to 9 |
| A new chat (the instructions already read) | 7 to 17 seconds | 0.2 to 0.4 |
| The first word after opening the model again | 28 seconds | 9 |

## 🏁 6.10.0: Cece Gigant Model Fast Motor, and Cece keeps itself up to date

- **🏁 A mode of its own.** Settings → Engine → **Cece Gigant Model Fast Motor** (`--engine gigant-fast`): the fast engine and nothing else, with every model. If it can't open one, it says why instead of going on with another engine
  without telling you. With an image, the engine that sees looks at it, and this one answers. The other modes still use it by themselves when it's the fastest.
- **🔄 Cece updates itself** on Windows: every few hours it looks for a new version and, if there's one, installs it in the background, without closing anything or asking. It's used the next time you open Cece, and the panel
  offers to do it right away. On Linux and Mac it tells you. To choose: Settings → Update, or `cece settings actualizar auto|avisar|no`.
- **🤖 The fast engine too.** Every day GitHub looks for a new version of the code it's based on, puts on top what Cece adds, runs all the tests on the five systems and, only if they pass, publishes a new Cece. What
  doesn't fit, or brings new dependencies, network access or anything else an engine doesn't need, waits for someone to look at it.

## 👁 6.9.6: a look at the image, and back to the fast engine

Cece's fast engine for big MoE models can't see. With an image, Cece opened the model again with another engine and stayed with it: on an RTX 5060 Laptop with 16 GB of RAM, Qwen4 35B took two and a half minutes
to answer, and from then on it wrote at 5 or 6 tokens a second instead of 80.

- **👁 It looks, and comes back.** The engine that sees opens only to look at the image, with your question in mind, and writes down what it sees. Then the fast engine opens again and answers with that, thinking included. The panel
  shows what it's seeing meanwhile. The same image isn't looked at twice, unless you send it again with another question.
- **🎮 ik_llama.cpp uses the graphics card with Qwen4 and DeepSeek V4.1.** For models with an Engram table Cece asked it for two things it can't do together, so it closed and went on with the processor alone: 6 tokens a second.
  Now, on that computer, 18 to 22.
- **💾 What doesn't fit stays on the disk.** With a graphics card, ik_llama.cpp copied to the RAM everything that didn't go in it, even if it didn't fit there either: 17 GB, on a computer with 16, ended up in the page file. Now they're
  read from the model's own file, and it doesn't go through the whole model before starting: it opens in 28 seconds instead of 66, with 5 GB of RAM still free.

## 🔋 6.9.5: fast every time, and still there without the charger

Trying 6.9.4 inside Cece on that same computer, and not just the engine on its own:

- **🎲 The speed depended on luck.** When a model opens, its big matrices are timed in 4 and in 8 bits, and 4 bits had to be at least as fast. They almost tie, so every few times 8 bits won: 1.1 GB less for experts in
  the graphics card, and half the speed (43 to 47 tokens a second instead of about 90). Now, if the experts don't all fit in the card, the space counts too.
- **🔋 A laptop whose graphics card is off** (many turn it off without the charger) opened the model with the processor: more than a minute to answer "hello". Now the fast engine uses the other card, the one inside the processor, and
  Cece says so. It's still slow, 4 to 6 tokens a second there, but it answers.
- **👁 With an image, an engine that can see.** With `--engine gigant`, Cece opened again the engine that can't see images yet, so nobody looked at the image.
- **🧹 One line in the log instead of forty** when the card has to repeat a step.

Measured inside Cece on that computer (RTX 5060 Laptop, 16 GB of RAM with 7 free, Qwen4 35B `IQ2_XS`, Turbo, 65,536 of context): **86 to 106 tokens a second in code** and 56 to 59 in ordinary text.

## 🎯 6.9.4: every matrix with the program that suits it best

With 6.9.3 measured with enough free RAM, the same computer (RTX 5060 Laptop, 16 GB of RAM, Qwen4 35B `IQ2_XS`) writes at **43 or 44 tokens a second, and with Turbo at 76 to 89 in code** and 40 to 57 in ordinary text. By then
everything was in memory, and what was left was the graphics card itself. Looking at where its time went:

- **🎯 Half of it went into matrices that aren't experts,** all done with the same split of the work, whatever their shape. One of them ran at a fifth of what the memory gives. There are now several splits; when the model
  opens they're timed on its own matrices, for a second at most, and each shape keeps the fastest one that gives the same result. On the RTX 5060, one by one, they are 1.3 to 3 times faster.
- **🗜️ `IQ4_XS` matrices stay in their 4 bits,** and exact. They used to be turned into 8 bits, rounding them. They take half the memory, so more experts fit in the card.
- **🧩 Experts in `IQ2_XXS`, `IQ2_XS`, `IQ3_XXS` and `IQ3_S`** have programs of their own in the card (timed and checked in the same way), and `IQ2_XS` also has its AVX-512 version in the CPU.
- **🏃 The card starts earlier.** It begins the first layers while the CPU is still preparing the rest; before, it waited two or three thousandths of a second on every word. And the big states aren't copied on every word any more.
- **🥁 Turbo is compared with not using it** from time to time, not only at the start of the answer.
- **🐛 A model that isn't Gemma 4 but whose file mentions a second position table** used it as if it were part of the first one, and its answers could be a little off.
- **🔌 The laptop's graphics card is off even though it's plugged in:** Cece says so, and where to look (the GPU mode in the maker's app).

Measured on that computer once the card came back: **87 to 93 tokens a second in code with Turbo**, 53 in ordinary text; without Turbo, 46 to 53. The first answer after opening the model, while the card fills up, 34.

## 📬 6.9.3: the graphics card hears the CPU

Measured on the same computer (RTX 5060 Laptop with 8 GB, 16 GB of RAM and very little of it free, Qwen4 35B in 2 bits, `IQ2_XS`): from 11 tokens a second to **30, and 34 to 39 with the Turbo drafter**.

- **📬 A mailbox that works.** The card and the CPU share the work of each layer through a piece of memory. On that RTX 5060 the card never saw the CPU's answer if it was already waiting for it: it gave up after a
  moment and the word was written again, the slow way. Every single time. Now the engine tries each kind of memory when it starts and uses one that works. If none does, it writes layer by layer.
- **📦 Its own store of experts in the RAM.** What isn't in the card used to be read through the system, in pieces of a few KB. Now whole experts are read straight from the SSD, several at once; the most used ones stay
  in the RAM that's free, and it's given back as soon as another program needs it. The card also fills up this way when the model opens.
- **⏱️ If the CPU is late, only that step is done again,** on Windows too: before, everything written so far was read again.
- **🥁 The choice between the two ways of writing also counts with Turbo.**

## 🥁 6.9.2: the fast engine, without the waits

Measured on a real computer (RTX 5060 Laptop with 8 GB, 16 GB of RAM, Qwen4 35B `IQ3_XXS`), the fast engine wrote at 11 or 12 tokens a second, the same as before. Two reasons:

- **📬 The mailbox.** With each layer, the graphics card leaves the CPU 2048 numbers in a piece of memory without a cache, and the CPU read them one by one. Now it reads them in blocks, and what it answers leaves
  at once.
- **🥁 It picks the faster of its two ways of writing**, one go or layer by layer, by measuring both while it writes. On that computer, layer by layer already wrote at 17 to 27 tokens a second. It checks again from
  time to time.
- **🔀 `--engine gigant-fast` is respected** with a model that llama.cpp can't open yet (Qwen4): another engine took its place without saying so.
- **💾 When it's already the fastest here, it's also used with little free RAM:** the other way needs several free GB just to open a model this big.
- **🩺 `--check`** also compares the two ways, and no longer calls a rounding difference an error. The log (`registros/gigant-fast.log`) says where the time of each answer goes.

## 👋 6.9.1: "hi" gets its answer

A big model (Qwen4 35B, on a laptop with 8 GB of VRAM and 16 GB of RAM) took 16 minutes to answer "hola". Three causes, fixed:

- **🪜 It no longer repeats what doesn't fit.** Cece Gigant Model Motor opens a model with everything (vision, speculative decoding) and removes things until it fits; each try takes minutes with a big one. Now it
  remembers how much free memory each try needs and goes straight to the one that fits, also if you change a setting or close Cece halfway. With more free memory, it tries again with more.
- **🏁 The fast way also with both graphics cards chosen** (the dedicated one and the one inside the processor): before, that choice left it out. It goes with the dedicated one; the other uses the same RAM as the
  processor. It's also tried from 60 % of the model in free GPU + RAM (before, two thirds).
- **👋 A greeting that opens a chat in the panel or the phone is answered without reasoning.** With `max` or `xmax`, a model could think for minutes before saying hi. Everything else reasons with the level you chose.

## ⚡ 6.9.0: the fast engine, faster

What Cece adds to its fast engine:

- **🎮 Models that mix formats use the graphics card.** Many good downloads (the ones made with an imatrix: `IQ3_XXS`, `UD-Q…`) give each part of an expert its own format. With one of those the original puts **no
  expert at all** in the card, and the CPU does everything. Now each part goes with its own.
- **📦 `Q2_K` and `Q3_K` too:** the original didn't know them in the card, and in the CPU it unpacked them number by number. With experts the size of Qwen 35B's, the CPU part takes 20 to 40 times less.
- **🧠 AVX-512** (Ryzen 7000 and newer, and others): it does the sums of the CPU 64 at a time. With `IQ3_XXS`, 1.5 times faster. Each computer measures both ways when it starts and keeps the best one for each format.
- **✍ It writes several words at once when it's repeating something** (fixing code, summing up, quoting), without a drafter model: it proposes what's already in the chat, the model checks it in one go and only what
  it would have written itself stays. It learns when it pays off, and stops when it doesn't. `--no-speculative` turns it off.
- **💾 It's also tried when the model almost fits** (at least two thirds of it, in GPU + RAM): the experts hardly ever used are read from the SSD. As always, if another engine turns out faster on your computer, that one stays.
- **🩺 `cece-gigant fast --check --port 0 --model FILE.gguf`** computes the same experts in your card, in your CPU and number by number, compares them, and says how long each one takes.

These times are from the CPU of the test machine; how much faster a whole answer is depends on your card, your RAM and the model: `cece bench MODEL --engine gigant-fast`.

## 🌋 6.8.0: the fast engine goes inside Cece Gigant Model Motor

- **🌋 One engine instead of two.** Cece Gigant Model Motor has the fast one inside, in the same program, and picks its own way for each model:
  - An MoE that fits in GPU + RAM but not in the graphics card alone: 🏁 the fast engine (the most used experts in the card, the rest in the RAM).
  - What doesn't fit in the RAM either, has an Engram table or sees images: GPU + RAM + SSD, as before.
- **📈 It keeps the fastest.** If on your computer one way writes slower than the other, it stops using it with that model.
- `auto`, `gigant` and `gigant-only` choose by themselves. `--engine gigant-fast` still works, to force it; `cece settings fast-motor no` turns off only that part.
- One program less to install and update. On Mac and ARM, Cece Gigant Model Motor goes without this part.

## 🐙 6.7.0: plugins from GitHub, one more engine, and the first piece in Rust

- **🐙 Plugins from GitHub with just the address:** `cece plugins install https://github.com/affaan-m/ECC`, or paste it in the panel (**Plugins → From GitHub**). It works with the plugins and skills made for
  Claude Code, Codex and others, and with Cece's own.
  - The AI finds and reads by itself the skill that fits what you ask. To choose it yourself: `/name what you want` in the chat (the panel suggests them as you type).
  - Nothing of theirs runs when installing. If a plugin brings programs, they stay off until you allow them.
  - Update, switch off and remove, from the panel or with `cece plugins update | off | remove`.
- **🏁 A new engine** for MoE models that fit in GPU + RAM but not in the graphics card alone: the most used experts live in the card, the rest in the RAM. `auto` tries it when it makes sense
  (Windows and Linux on x64, with a dedicated graphics card); by hand, `--engine gigant-fast`.
  - To go faster, when two experts are almost tied it picks the one already in the card: the text can change a little. `--precision strict` makes it exact.
  - With small test models it gives the same numbers as llama.cpp. **The speeds its authors give haven't been checked here:** we have no real graphics card to test with. Compare on yours with
    `cece bench MODEL --engine gigant-fast`.
- **📈 Cece notes how fast each engine writes each model on your computer,** and `auto` uses it: if the new one turns out slower than the one you had, it goes back.
- **🦀 Cece starts moving to Rust,** piece by piece: the plugins from GitHub are the first. The plan: [RUST.md](RUST.md).

## 🌍 6.6.1: the tunnels to the Internet work again

- **🌍 The three free services of «Tunnels» had changed how they work,** and Cece couldn't open any of them:
  - **Serveo** answered «Permission denied (publickey,keyboard-interactive)»: it lets you in without a password, but in a way that Cece had closed.
  - **Pinggy** now wants a key. Cece makes one for each tunnel and throws it away when it closes: yours are never used.
  - **localhost.run** did connect, but its addresses are different now, and Cece stayed «connecting» for ever.
- They're no longer told the name of your user on this computer.
- If a service doesn't let you in, or doesn't say its address, Cece says so and tells you to try another, instead of insisting.
- **⚡ Updating on Windows with an NVIDIA downloads much less:** the CUDA parts (more than 500 MB) hardly ever change, and what's already in place isn't downloaded again. It starts to count from the next update.

## 🎯 6.6.0: tell Cece what you're going to use it for

- **🎯 A short test the first time,** when the installer ends or, if you skip it there, the first time you open the panel or the app: programming, chatting, an agent that does things for you, making images,
  videos and files, writing and studying, understanding images and documents, talking out loud, or using it in other programs. **Three at most.** With that, Cece:
  - recommends you a model that fits your computer and offers to install it (or, if the computer is very short of memory, to use one by API);
  - starts your new sessions in the right mode: with tools, or only chat.
- It asks only once, and you can skip it. To change it: `cece quiz` (or `cece quiz 1 3 4`), «Change» in **Settings** or `/quiz` in the chat. The answer stays on your computer.
- Updates from the app, or installs with nobody in front, don't stop to ask. To install without the question: `CECE_SIN_PREGUNTAR=1`.

## 🎁 6.5.0: the AI makes files, you see them in the chat, and models download faster

- **🎁 What the AI makes comes out in the chat.** Ask a **Standard** session for a picture, a video, a sound, a PDF, a web page or a `.zip`: you see it (or play it) under the answer and can download it,
  on the computer and on the phone, also when you open the session again. Until now only the agent that drives the whole computer could make them, and the chat didn't show them.
- **🗜 `comprimir`, a new tool:** makes and opens `.zip`, `.gz`, `.tar` and `.tar.gz` without any other program (up to 4 GB in a `.zip`; more, in a `.tar.gz`). When it opens one, nothing can get out of the folder it
  goes to, what you already had there isn't replaced unless you ask for it, and a damaged archive is reported instead of being taken as good.
- **⚡ Big models download in several connections at once** (6; `cece settings connections 8`, from 1 to 16, or `--connections` with `install`). Most servers limit each connection, so together they go
  faster: in our test, three connections took a third of the time. If your line was already full with one, it won't change. It's the same for every model.
  - Cut it, close Cece or lose the Internet: it goes on where it was, each part with its own.
  - The progress now says how much there is, the speed and the time left.
  - A small file, a server that can't send parts or a disk without room to join them: with one connection, as before.
- **🪟 Windows: files don't get lost when several things are written at once.** With helpers working at the same time, a file could fail to be saved because another program held it for a moment. Cece now
  waits and tries again, and never removes what you had before the new one is in place.

## 🐝 6.4.0: helpers, a memory that fills itself in, and private means private

- **☁️ Models by API work better and answer sooner:**
  - **They get the tools the way their company does it (function calling).** Until now they read about them in the instructions, and some models answered with their own kind of call, which the
    company turned into an error or an empty answer (gpt-oss in Groq, for one). If a call comes out wrong it's tried again; if a model doesn't take tools, they go in the text as before.
  - **They no longer think as much as the models of your computer.** The `pensar` setting (`xmax`, for example) also applied to them: minutes of thinking and the tokens per minute gone. Now they
    think just enough, unless you choose the effort in the chat or with `cece settings think-cloud high`.
  - **They don't wait in line.** Requests to the same model went one after another: the title of a chat held up your next message.
  - The titles and the notes are made by a small model of the same company, so they don't spend the plan of the one you use.
- **🐝 Helpers:** for heavy work, the AI creates up to six helpers like itself, gives each one a part and joins what they bring. With models by API, up to three work at the same time; with one of your
  computer, by turns. You see what each one is doing. They follow the permission of the session and can't create more helpers.
- **🧠 The memory fills itself in:** after answering, the AI notes down what's worth remembering about you (what you tell it and what you do), without asking. You see it under the answer, and in
  **Memory** you can delete it, all of it if you want, or turn it off (`cece settings notes no`). It never notes passwords, keys or card and document numbers.
- **🔒 What's local stays on your PC:** what you say to a model of this computer isn't sent to any company: not if you go on with a model by API in the same chat (it starts from your new message), nor
  in the title, a summary, the search in old chats or the memory. A model that's no longer installed isn't replaced by one by API either. Searching the web still sends the words it searches. What was in
  the memory from before starts as private: tick «also models by API» in **Memory** for what you want them to know.
- **🌋 Cece Gigant Model Motor: NVIDIA cards go with Vulkan**, also when they have CUDA. CUDA is only used if Vulkan can't with your card (or with `CECE_GIGANT_CUDA=1`), so the installer no longer
  downloads its library (76 MB).

## ☁️ 6.3.0: all your AIs as one, and the AI with hands

- **☁️ Cloud Auto (`cloud:auto`), in API keys:** all your keys as if they were one. Each message goes to the best AI that has room; if one is full, fails or your message
  doesn't fit, the next one answers. It shows who would answer now, what you've used of each plan and how long each one is resting. The idea comes from
  [FreeLLMAPI](https://github.com/tashfeenahmed/freellmapi); the code is Cece's. The ones that only work paying don't take part until you tick them.
- **🔑 Any API and any model:** eleven more companies (Cerebras, Mistral, OpenRouter, NVIDIA, Cohere, Z.ai, Hugging Face, OpenCode Zen, Ollama Cloud, SiliconFlow, xAI) and «Any
  other…»: a name, an address and, if it needs one, a key. If you don't choose a model, it takes the best your key can see.
- **🐛 The errors with API keys:**
  - «413 Request too large… tokens per minute»: Cece learns what your plan takes and sends that: the tools summed up and the old, long parts trimmed. Before, a session
    with several plugins sent 18,000 tokens to a plan of 8,000.
  - «curl: (55) Send failure»: it tries again by itself, on a new connection. Big pictures go smaller (they were what got cut most). If it's cut halfway through an
    answer, it goes on from there.
  - If the model you chose can't answer, another of your AIs does, and it says which one. You can switch it off.
  - «The connection was cut at 36 MB»: a short cut isn't worth a message any more: the download goes on in a second. It notices a dead connection in 20 s instead of
    60, asks another DNS if yours fails, and only says something if there's really no Internet. The installer keeps what it had downloaded even if you close it.
- **🖐 The AI opens your browser and your apps:** in a normal session it searches, opens results, fills in forms, chooses, answers the page's messages, and tries the apps:
  it opens them, reads their screen and clicks. Before, only the «operador» agent could. It asks before each click unless you give it full access.
- **🌋 Magnitude is now Cece Gigant Model Motor** (`--engine gigant`; the old name still works), and faster:
  - **It uses NVIDIA cards with CUDA.** NVIDIA's library that it needs was missing, so it had been going with Vulkan. Cece gets it from NVIDIA (80 MB, once).
  - It's based on Magnitude 0.3.54: models that don't fit in the card no longer read with untuned programs, and they need less memory with Vulkan.
  - After updating, it compiles itself for your card again, once. On the processor alone it goes as fast as before.
- **⚡ Less waiting before the first word:** with models of this computer, the instructions of the tools take less than half (and less still, with many plugins). Pictures that
  the processor has to look at go at half the size. And when a cloud model can't see a picture, another of your AIs describes it in seconds, instead of opening
  a big model here.
- **🌍 Tunnels:** the page shows a preview of what the other device sees, asked for through the tunnel itself: if it's there, it works. The access page is new, and links
  to it show a title in chats. The key is hidden until you ask for it.
- **🐛** An app left running in the background by the AI (Linux and macOS) kept the AI waiting 30 s and was closed.

## 📲 6.2.1: the Android app installs from the web

- **📲 Install it from the computer:** in Cece, **More → Phone** has a second QR code, «Install the Android app». Point the phone at it and its page
  (`http://YOUR-PC:8090/app`) downloads the app from the computer, says what to tap, and leaves it paired. No store, no cable. On an iPhone it explains how
  to add Cece to the Home Screen.
- The computer keeps the app up to date by itself: it downloads it from its release on GitHub when it's missing or there's a newer one, and checks its SHA-256.
- **🔁 The app updates itself:** when the computer has a newer one it says so, and **Update** installs it. Android asks before installing.
- A link can't take the app to another computer without asking you first, and a phone that's already paired doesn't mind an old QR code.
- Every version is tried on a virtual Android before publishing it: installed from that page with Chrome, connected and updated (`android/probar.py`).

## 📱 6.2.0: a new phone app, a video player and long chats faster

- **📱 The phone app, new from top to bottom** (the web page and the Android app): the same look as the computer's panel, with everything it has — sessions, projects, models,
  voice, live — and a bar with **Chat, Videos, Files and Computer**. The Android app finds the computer by itself on the Wi-Fi, checks that it's really yours before
  sending its key, uses the microphone, and has a real full screen.
- **🎬 A video player,** on the phone and on the computer: **Videos** has all the movies and series of the computer with their picture, what you were watching and where you
  left it, and the next episode by itself. Speed, quality, sound track, subtitles (also old ones that aren't UTF-8), double tap or arrows to jump, full screen. What
  the browser can't play is converted while you watch.
- **📂 Files:** the library and the whole computer — Desktop, Downloads, disks — from the phone and in the panel. Watch, listen, open, download; deleting is only in the
  library, and goes to its trash. Never Cece's own data (keys, chats, phones). From the phone it needs a paired phone with control of the computer.
- **🔌 No more «Failed to fetch»:** if the computer sleeps, the Wi-Fi changes or the engine closes, the page says so, waits and goes on by itself. What you had written
  stays, and an order isn't done twice. If the engine closes by itself, the app opens it again (three times in ten minutes at most) and keeps why in `app-motor-anterior.log`.
- **🧠 Long chats, up to twice as fast** (context of 64k): the memory of the conversation goes in 8 bits, as in the other engines, and in order in the RAM.
  Measured on the test machine (2 cores, no graphics card), the same text word by word: with 24,000 tokens it reads at 400–415 tok/s (before, 250–270) and writes at 38
  (20); with 60,000, it reads at 140–175 (95) and writes at 18.7 (9.6). It's for what runs on the processor: the own engine and ik_llama.cpp. And it takes 4 times
  less RAM in the own engine, so the 64k context fits in more computers. `--kv f16` or `--precision strict` keep it in 16 bits.
- **👁 `/live`:** the AI sees the screen; you don't get the picture of it in the chat any more.

## 🎤 6.1.0: talk to it

- **🎤 Give orders with your voice:** the microphone next to the send button. Say it, and when you stop talking it goes by itself; the microphone stays on for the next one.
  «Stop» stops the AI. The actions that need your permission still ask for a click.
- **Live, in the side bar:** a conversation out loud. It listens, thinks and answers with its voice while it's still writing, and you can cut in by talking over it. With
  any model, and with the same folder, mode and permissions as the session. Escape or «End» closes it, and so does going to another page: the microphone never stays on.
- **In your computer and without Internet:** it listens with Qwen3-ASR 0.6B and speaks with Kokoro, with the processor, so the graphics card is for your model. 1.3 GB,
  downloaded once, after asking. It speaks Spanish and English (woman or man); in other languages it uses the voice of the system. Without downloading anything you can
  use the browser's own service, but then your voice goes to Google or Microsoft.
- `cece voice`: `install`, `say "Hola"`, `listen recording.mp3` (writes what it says), `remove`.
- **🏷 The AI names the conversations** when it answers: a short title that says what they're about, instead of the first thing you typed. Also in the terminal.

## 🔗 5.11.0: paste the page of a model, and that's it

- **Any page of a model on Hugging Face:** `cece install https://huggingface.co/Qwen/Qwen3-4B` (or the box in the panel). If it's the original, which has no GGUF, or a version
  for other programs (AWQ, MLX…), Cece finds its GGUF: first the one of the same author, then the ones of those who do this for everybody. Until now it said «has no GGUF
  model» and stopped. It never installs another model with a similar name; if nobody has published it, or it's a LoRA, it says so.
- **🎯 The quantization is chosen by the computer you have,** not by the memory free at that moment: with a browser open it always got the worst one. It leaves room for
  the system, and counts the graphics card that a laptop turns off on battery.
- **Models with an Engram table:** the table is read from the disk and takes no memory, so it doesn't count: they get a better quantization. Cece knows it by reading the
  first megabytes of the file.
- The panel shows which one is for your computer and why, and the reason when a download fails.

## 🎬 5.10.0: the AIs see videos

- **Videos:** attach one in the panel (button, drag or paste), on the phone, or with `/video PATH` in the terminal. Cece takes frames of the whole video, tells the AI the
  minute of each one, and it answers about what happens. It works with any model that sees images, local or by API: up to 27 frames, in 3 pictures. Of any size: it goes
  straight to the disk. The AI doesn't hear the sound. It needs ffmpeg (the installer puts it).
- **In a session,** the AI can look by itself at the images and videos of the folder, and look closer at a piece of a video.
- **Models that can't see** (also those by API, like DeepSeek) get images and videos described by the smallest of your installed models that can.
- **Images:** WebP and AVIF, and very big photos, now work with every engine. Animated GIFs are seen moving.
- **API:** `{"type":"video_url","video_url":{"url":"data:video/mp4;base64,…"}}`.

## ☁️ 5.9.0: Groq, and choose the model of each company

- **Choose the model:** in the panel's **API keys** each company has a list with the models your key sees; the one you choose is the one it uses. In the chat (also on
  the phone) you can choose any of them for that session. In the terminal: `cece keys model openai`. Those that aren't for chatting (voice, images…) don't show up.
- **Groq:** `cece keys set groq` or the panel, and `groq:openai/gpt-oss-120b`, with the same thinking levels. It respects the limits per minute of its free plan: it asks
  for shorter answers if needed, and if the company says to wait a few seconds, it waits and goes on by itself (with OpenAI too).

## 🔑 5.8.3: a place for your API keys

- **🔑 API keys, in the side bar of the panel:** paste your key of OpenAI, Anthropic, Google, Kimi or DeepSeek, and Cece saves it and tests it. Their models then show up
  in the chat. Until now it could only be done in the terminal (`cece keys set openai`).
- The keys that let other programs use Cece are there too (before, in Settings).

## 🗂 5.8.2: one folder for each project

- **🗂 Each project gets its own folder in `projects`,** made by Cece with the name of what you ask for: «hazme un juego de naves» → `projects/juego-de-naves`. If you
  name one that's already there («mejora el juego de naves»), it goes on in that one. If nothing is saved, no folder is left.

## 📁 5.8.1: everything in `projects`

- **📁 What the AI creates is saved by itself in `UserAndChats/projects`:** the files of the sessions, those of the agent that controls the PC, and the images, videos
  and audio. It still goes elsewhere if you choose a folder or say where.
- What was in `UserAndChats/espacio` moves there by itself.

## 🖤 5.8.0: sessions that work, plugins, and a black panel

The ideas of [DeepSeek Harness](https://github.com/deepseek-ai/deepseek-harness), inside Cece itself: nothing else to install or open. (5.7.0 opened it as a
program apart: that button and its 1 GB download are gone.)

- **🖤 A new panel, all black:** the sessions on the left, by folder; one box to ask for anything; what it did, folded away under each answer, or whole in *Trajectory*.
- **🧭 Three ways of working.** *Standard*: works in the folder you choose, step by step, until it's done. *Plan*: only looks and proposes, and you say when to
  carry it out. *Only chat*: no tools.
- **🔐 What it may do, for each session:** ask before changing, read only, or full access.
- **✅ A to-do list you can see,** which stays with the session. It also edits pieces of a file instead of writing it all again, searches your earlier sessions, and
  follows the `AGENTS.md` or `CLAUDE.md` of the folder.
- **⌨️ `/` for commands and `@` for files.**
- **🔌 Plugins on and off with a switch,** and any made by others that speaks MCP: six known ones with a click (Playwright's browser, Chrome DevTools, library docs, memory,
  step-by-step thinking, Notion) or paste its JSON. In the terminal: `cece plugins on|off|add|remove`.

## 🌍 5.7.0: tunnels

- **🔌 Cece's own plugins in any program that takes MCP servers:** `cece mcp`.
- **🌍 Tunnels** (in the panel, or `cece tunnel`): **at home**, for the devices of your network, and **to the Internet by SSH**, through a server of yours or a free
  service (localhost.run, Pinggy, Serveo), without touching the router. Nobody gets in without the key of the tunnel, new every time; the phone page also asks for
  its code, and the API for an API key. From the Internet nothing can control the PC unless you allow it. They close by themselves.

## 🔗 5.6.0: paste the link of a model

- **🔗 `cece install gguf: LINK` installs the model of any Hugging Face link:** the repo, one of its folders (`/tree/main/Q4_K_M`), a branch or a single
  file. It also understands a Markdown link, and `cece instalar gguf:` with nothing after it asks for the link, so the terminal can't break it on
  its `( ) [ ] &`. The same in the panel, in Models. With a link, Cece installs that repo or says why it can't, never another one.
- **📦 Repos with several versions of the same quantization are no longer mixed up.** `IQ2_XS`, `IQ2_XS-Engram-Q2_K`, `Q2_K` and `Q2_K-Fast` are now four
  different downloads, the same model repeated in a folder is counted once, and a LoRA is no longer taken for the model.
- **💽 It checks the disk space before downloading,** without counting again what was already downloaded.
- A model split in parts on another website: all its parts are downloaded.

## 🎮 5.5.2: two very different cards

Found by sharing Muse Glimmer 1.5 30B (10.7 GB) between an RTX 5060 with 8 GB and the Radeon 780M inside the processor. Magnitude took both, but
divided the model by their speed alone: it wanted 9.1 GB in the RTX, which has 7.5 free, and gave up.

- **🌋 Magnitude now gives each card what it can hold.** What doesn't fit in the fast one goes to the other, counting the real size of each part of the
  model ([what changes](../cmake/magnitude.patch)).
- **💬 When there isn't enough memory for both, Cece says how much RAM to free** (the integrated card uses the RAM), and no longer suggests the engine it has
  just ruled out.

## 🚫 5.5.1: why your graphics card isn't there

Found by installing 5.5.0 on a laptop whose RTX had stopped working: it just wasn't in the list.

- **🚫 A card that's in the computer but can't be used is now shown, with the reason and what to do:** Windows stopped it (error 43), it's off on
  battery, it's disabled, or it has no driver. In `cece gpu`, `cece computer`, the panel, and when a model opens, because without it the AI is much slower.
  On Linux, the same for an NVIDIA without its driver.
- **🎮 You can choose a card that's off now** (`cece gpu both` on battery): it's saved, and used as soon as it's back.
- **🧹 No more «ggml_cuda_init: failed to initialize CUDA»** in every command.

## 🎮💽 5.5.0: choose the graphics card and the disk

- **🎮 Choose the graphics card: one, the other or both.** `cece gpu` shows them and asks; also `cece gpu both`, `cece gpu radeon`, or the
  cards in Settings. It works with every engine. It's saved by name, so it still means the same card if the list changes, and if the
  one you chose isn't there (many laptops turn it off on battery) Cece says so and goes on with what there is.
- **🌋 Magnitude can share a model between two cards,** even NVIDIA + AMD. Its engine already knew how, but the program it's distributed as
  only let you pick one: Cece adds that option ([what changes](../cmake/magnitude.patch)). When the model opens, Cece says how much each card holds, or why
  only one is used: some models (Qwen4, with its Engram table) can't be split, and others are faster in one card.
- **💽 Choose the disk the AI runs from.** `cece disk D:` (or Settings): new models go there and it offers to move the ones you have, with
  their vision and their drafter. The original is only deleted once the copy is checked; if you stop it, everything stays where it was.
  `cece disk --measure` says how fast each disk really reads. If the disk isn't connected, Cece says so instead of downloading the model again.
- **⚙️ The panel's settings apply from your next message.** Before, choosing another engine or graphics card there did nothing until Cece was
  restarted, although it said otherwise.
- **🐛 The panel hung while a big model was opening,** if you were looking at the Monitor: each second it asked again and it ran out of answers, for
  minutes with Magnitude. Now it keeps working and shows what it's opening and how far it is.
- **🐛 The panel's download bar stayed at 0 %** (since 5.4.2).
- **🐛 `--gpu all`, `--gpu auto` and `--gpu no` meant «card 0»,** and the own engine could take the wrong card, because it numbers them in another order.
- **🎮 With «auto», Magnitude is told which card to use** when there's more than one: by itself it takes the first it sees, and on some laptops that's
  the integrated one. And with «none» or another card chosen, ik_llama.cpp no longer uses the NVIDIA to read the prompt.
- **🚦 The queue limit (`settings servir-cola`) let more requests in** than it said if they all arrived at once.
- **📝 One line, not three,** to say which engine runs a model that doesn't fit in the graphics card.

## 🔧 5.4.2: big models on a small graphics card · updating with Cece open

Found by running Muse Glimmer 1.5 30B (10.7 GB) on a laptop with an 8 GB RTX and 16 GB of RAM:

- **🐛 A drafter without its vocabulary broke the model.** The DFlash-2 of Muse Glimmer is published without it; ik_llama.cpp stopped there and
  Cece blamed the model, for a week. Now Cece copies the vocabulary from the model into the drafter, and if a drafter fails, only the
  drafter is dropped.
- **🏎️ Faster writing when the model doesn't fit in the graphics card:** less spare graphics memory, the conversation in 8 bits (in 16 with `precision strict`), and no drafter
  when that space is worth more for the model. Measured there in turns, with the laptop also in use: before 1.9 tok/s, now 2.1–3.6,
  and 1.1–3.0 with the drafter. To use the drafter anyway: `cece dflash MODEL`.
- **🌋 Magnitude isn't tried when it can't work.** What isn't an expert must fit in the graphics card; if it doesn't, Cece goes straight to an
  engine that can split it, instead of spending minutes on five attempts. The reason is also the right one now (memory, not a
  measurement line that says «error»).
- **⏳ Magnitude says what it's doing while it opens a model.** After an update it compiles itself for your graphics card (18 minutes on that laptop, only
  the first time) and it looked as if it had hung. Qwen4 35B, which suits that laptop much better, then writes at 13–19 tok/s there.
- **👁 A very big vision part (3.9 GB in Muse Glimmer) is only opened when there's an image,** if everything together doesn't fit. Always: `--vision always`.
- **🔧 If llama.cpp, the last backup, runs out of memory,** it tries with less (conversation in RAM, CPU only, shorter context) instead of giving up.
- **📦 Updating with Cece open left half the files.** Now the installer changes all or none, also while Cece is open (the open one stays as it
  was until you open it again), and waits 15 seconds instead of 10 minutes.
- **✋ Two quick `Esc` to stop the agent** sometimes counted as one. Slow mouse movements now count too.

## 🔧 5.4.1: Muse Glimmer 1.5 opens · an engine's error isn't repeated

- **🐛 Muse Glimmer 1.5 didn't open** in Magnitude («token_embd.weight must be a matrix») nor in ik_llama.cpp («unknown projector
  type», «Parser Error: Expected %}»), and ended up in llama.cpp, without vision. Both engines are updated to the versions
  that know it: Magnitude 0.3.51 (which also brings its DFlash-2) and ik_llama.cpp `a65eac8`.
- **👁 If an engine only fails with the model's vision,** the model opens in that engine without vision, instead of losing the
  speculative writing first and the engine later.
- **📝 What an engine can't read is said once.** Before, each time you opened the model it went through all the attempts again,
  with the CPU too. Now Cece remembers it and goes straight to the next engine, until a new version of that engine arrives.
- **📦 ik_llama.cpp with CUDA** is published apart and takes a couple of hours more: the installer says so and doesn't mix versions, and
  if yours is still the previous one and can't read a model, the new one opens it with the CPU.
- **🔧 Updating a compiled Cece kept the old ik_llama.cpp** (CMake's cache held its version). Now it takes the new one.
- **💭 Models that can't stop reasoning** (Muse Glimmer) reason as little as they can with «no», instead of as much as they can.

## 🎥 5.4: live screen · DFlash-2 for each model

- **🎥 «Live» is now live.** Before, each message carried a screenshot. Now Cece watches the screen all the time (about 7 looks a
  second, in memory) and the agent always works with what's there at that moment. After each action it waits until the
  screen settles instead of a fixed time. Nothing is saved: no image files, and none in the chat.
- **🗣 You can correct it while it works or answers,** typing or with your voice (🎤, with the browser's own speech service): it stops
  what it was saying, reads you and goes on from there.
- **✋ You go first:** if you move the mouse, it waits. `Esc` twice (Windows) or the mouse in the top-left corner stops it.
- **⚡ DFlash-2, the guesser of Muse Glimmer 1.5, for every model that has one.** Each drafter only works with the model it was trained
  for, so Cece looks for the one of yours (in its own repo or in a separate one), checks that it really fits (width and
  layers) and downloads it once: when you install a model, or the first time you open it with ik_llama.cpp or Magnitude.
  The text is the same with and without it. For a model you already have: `cece dflash MODEL`. Off: `cece settings dflash no`.
- **🔧 With a DFlash drafter, ik_llama.cpp failed to start twice before working:** it doesn't accept a drafter and the dictionary at
  the same time. Now DFlash goes alone from the first try, ik_llama.cpp measures while it writes how many words are worth
  guessing, and if the drafter is the one that fails, only the drafter is dropped.
- **🆕 Muse Glimmer 1.5 30B** in the catalog, with its drafter.
- **🔧 «No disk space»** was the wrong reason when a repo only has the model uncompressed: now it's installed.

## 🌐 5.3: internet and images in the chat · answers that aren't cut

- **🌐 Any model searches the internet, opens pages and looks at images by itself** in the normal chat (panel, phone and terminal),
  without choosing an agent. It searches with your own browser, in a window apart, with no keys; also with SearXNG, Tavily or
  Brave Search. Only public addresses: each one is checked, redirects included, so that a page can't make the model read
  your router or the panel. What pages say reaches the model as information, never as orders. Off: the **🌐 web** switch, or
  `cece settings internet no`.
- **✂️ Answers are no longer cut halfway.** After reasoning, the answer was limited to 4096 tokens (seen on a real PC: it stopped at
  exactly 4096). Now it can use all the context that's left and, if even that runs out, it goes on by itself and the
  pieces are joined without repeating anything. A limit set by you (`--max`, `max_tokens`) is still respected.
- **📡 If the connection drops** (the phone locks, the Wi-Fi changes, the tab closes), the answer goes on in the PC and is whole in the
  chat when you come back. The stop button now really stops it.
- **👁 Images for any model:** if it was opened without vision, it opens again with it; if it can't see, another installed model
  describes the image, or its text is read (OCR).
- **📷 The phone sends photos,** and has a stop button.
- **🔧 An agent that used up its steps** stopped without answering: now it answers with what it has.

## 🌋 5.2.1: models bigger than the memory answer · downloads that survive cuts

- **🐛 A model that didn't fit gave no answer** (seen with Qwen4-35B-A3B on a 16 GB laptop). Two causes, both fixed:
  - **Reasoning «medium»:** Qwen4's template only accepts xhigh, high, low and off, and rejected every message. Cece now
    reads from the model which levels it accepts and uses the closest one, in every engine.
  - **Magnitude gave up too soon:** it was tried with everything on (vision and speculative writing) and then with the CPU
    only, where a model like that never fits. Now it drops what takes up memory one step at a time (vision, speculative
    writing, a context over 8192), and tries the CPU only if the whole model fits in RAM.
- **📝 It remembers what worked** with each model and starts there, and doesn't repeat what didn't fit unless there's more
  free memory: that was minutes of waiting before the next engine took over.
- **📏 64k tokens of context by default** (it was 8k), in the chat, the panel and the API. If its memory would take more than
  a quarter of what's free, or push out of the GPU a model that fits in it, Cece lowers it by halves, never under 8k.
  `cece settings contexto N` sets it by hand, and then it's respected.
- **⏳ The panel and the phone say what's going on** while a model opens, instead of staying silent for minutes.
- **🔁 Downloads resume by themselves** after a cut (`curl 56`, Wi-Fi, a PC that fell asleep…), from where they were. They
  keep the PC awake, check the final size, and tell a missing file (404) or a gated model (401, 403) from a passing failure.
- **🪟 The Windows installer** also resumes its downloads, waits for you to close Cece if it's open, and no longer says
  «Installed» when it wasn't.
- **⚡ ik_llama.cpp with CUDA** comes in one package per NVIDIA generation (RTX 20 to 50), so it's a much smaller download.

## ⚡ 5.2: Windows installs in minutes, with Magnitude inside

- **⚡ The Windows installer (x64) downloads Cece ready to use** instead of building it: every engine, the app and the whole of
  Magnitude in one package, built and tested by GitHub Actions, and checked with its SHA-256. With an NVIDIA it also brings
  CUDA (no CUDA Toolkit needed). If the download fails, it builds it as before; `$env:CECE_COMPILAR = "1"` chooses that.
- **🧠 ik_llama.cpp comes in two copies,** AVX2 and AVX-512, and Cece uses the best one for your CPU.
- **🐛 `LNK1181: cudart_static.lib`:** the installer failed in a window opened before installing CUDA, or by another program.
- **🔋 Laptops that switch the NVIDIA off on battery:** the installer brings CUDA anyway; it's used when the card is back.
- **🏎️ Speculative writing** stays always on, in every engine.

## 🔧 5.1.1: installing with CUDA in a reasonable time

- **⚡ CUDA is built only for your NVIDIA** (`120a-real` on an RTX 50). Before, it was built for eight generations: on a laptop with
  an RTX 5060 and 16 GB of RAM it wasn't finished after three hours. `CECE_CUDA_TODAS=1` builds them all, as before.
- **🧠 Fewer files at once with CUDA,** according to the RAM: with 16 at a time a 16 GB PC ran out of it.
- **⚠ The Windows installer warns** if Windows has stopped the NVIDIA (code 43), since no program can use it like that.

## 🌋 5.1: Magnitude mode by itself when the model doesn't fit · fixes

- **🌋 The model doesn't fit in GPU + RAM → Magnitude mode, without choosing it** (`auto`, `mixto`, `magnitude` and `ik`; chat,
  server, app and `bench`). Magnitude runs it if it has experts or an Engram table and there's a graphics card. If it can't
  (unknown architecture, no experts, no graphics card or a failed load), ik_llama.cpp reads and the own engine writes, with
  what doesn't fit on the SSD, and Cece says why. Off: `cece settings magnitude no`.
- **🐛 `ik` with a model bigger than the RAM:** its fast paths copied the whole model to RAM and the system could run out of
  memory. Now they're only used if it fits; otherwise it reads from the SSD.
- **🐛 `--max` / `max_tokens` was ignored** by `ik`, Magnitude and the API models when the reasoning used it up (24 tokens
  asked, 4,028 written). It's a limit again.
- **🐛 Containers with a memory limit (Docker, Linux):** Cece counted the whole computer's RAM and the system could kill it.
- **🐛 With very little free RAM** it said that all the experts were in RAM; `bench` skipped Magnitude and ik_llama.cpp when the
  own engine couldn't load a model; `mixto` with a model the own engine doesn't know went to llama.cpp instead of ik_llama.cpp;
  Magnitude's errors now say what happened («it needs 1.5 GB of memory and there are 0.6 GB free»).
- **📱 Cece as administrator on Windows:** the phone server works again for the library and the chat; the console, the apps and
  the agents stay off from the phone.
- **🌍** The own engine's messages and the thinking levels, in English.
- **🧪 Checked** with a real memory limit: a 1 GB model with experts in 750 MB of RAM (21.5 tok/s) and a 600 MB one without them in
  330 MB. Not checked: Magnitude with a real graphics card (there's none here).

## 🚀 5.0: the agent as administrator · ⚡ faster on CPUs without AVX-512 · 🎮 more free VRAM · fixes

- **🔐 `cece settings permissions ask|free|admin`** (replaces 4.11's `censure`, whose name promised something else): what the
  agent may do on the computer. New **`admin`**: it acts without asking and as administrator; the system asks once, at the
  start (Windows reopens Cece in an administrator window; Linux and macOS ask for the `sudo` password). The model is always the
  same and keeps its original behavior. The agent is also told that text in web pages, files and screens isn't an order.
- **⚡ CPUs without AVX-512** (Ryzen up to Zen 3, Intel N100/N150, 12th-14th gen Core): the own engine has its own AVX2 kernels for
  Q4_K, Q5_0, Q6_K and Q8_0. Measured: +18 % reading and +5 to +18 % writing, the most with speculative writing.
- **🎮 More VRAM for the model:** the app draws the panel with the CPU instead of the graphics card (Windows and Linux).
- **🧹 The PC optimizer also runs before loading a model** (at most every 3 minutes), and the PC doesn't go to sleep in the
  middle of an answer or a long task.
- **🐛 Fixed:** the server split each model with the RAM and VRAM that were free when Cece was opened, not when loading it: after
  opening a game (or closing it) the split was wrong.

## 🔐 4.11: agent permissions and administrator · 🧹 PC optimizer · 🏎️ faster `ik` · fixes

- **🔐 `cece settings censure no|yes`** — only the permissions of agent mode; the model keeps its original behavior.
  `no`: it asks you before each action (terminal, panel or phone) and can request administrator commands. Those are
  asked every time (no «yes to all») and the system always has the last word: UAC, `pkexec`/`sudo` or the macOS password.
  `yes` (default): acts without asking, without administrator.
- **🧹 PC optimizer (Windows):** at start, programs you aren't using give back the RAM they don't need. No system setting
  is changed and nothing is closed, except what you list in `cece settings close …` (closed as with the X). `cece optimize`
  also shows who uses the graphics card. Cece and its engines leave the Windows 11 power-saving mode. Off:
  `cece settings optimizar no`.
- **🏎️ `ik` engine on the CPU:** weights repacked in RAM (`-rtr`) when the model fits: +25 % writing, +10 % reading here.
- **🐛 Fixed:** `bench` with `ik` measured one cached token from the 2nd run on (reading looked 20× slower); in the own
  engine, restarting the thread pool could end a job early; experts cached in RAM use 2 MB pages on Linux; the phone now
  shows what it's asked to allow, not only the tool's name; wrong reason shown when `ik` retried its start.
- **🐛 More fixes:** API requests with fields set to `null` (many clients send `"max_tokens": null`) answered 500; a field of the
  wrong type is now a 400. `/forget all` clears the memory (it only removed the entries containing «all») and `/think low|medium|high|custom` work.
- **🧪 Checked:** the real Magnitude engine loading, serving and writing on the CPU (its first start tunes itself, ~4 min here; the
  next ones, seconds); the engines, the server with malformed requests and damaged model files under AddressSanitizer and UBSan.
- **🌍** Messages that were still in Spanish, and Tab completion with the English commands.

## 🌍 4.10: everything in English · ⚡ ik_llama.cpp replaces llama.cpp · 🌋 Magnitude mode · 📱 Android app · 💪 ARM64

- **⚡ ik_llama.cpp everywhere in the mixed engine:** ik_llama.cpp reads the prompt and the own engine writes; the
  llama.cpp reader is gone (`--reader llama` now means ik). llama.cpp stays only as a backup for a model nobody else can
  open. The own engine (`nucleo/`) is unchanged.
- **🌋 Magnitude mode:** `--engine magnitude` uses ik_llama.cpp + the own engine when the model fits in fast memory
  (GPU + RAM) and Magnitude when it doesn't; `--engine magnitude-solo` uses Magnitude alone.
- **🔁 No more endless repeats:** each model family gets its recommended sampling (Qwen 3.x/4: temp 0.7, top_p 0.8,
  top_k 20, presence penalty 1.5; thinking and coding variants too), presence penalty in the own engine with a 256-token
  window, and the loop guard now catches repeated lines (also numbered lists, like the «Texture Modeling» case).
- **🏎️ Faster writing (tg):** ik_llama.cpp starts with its lossless fast paths (merged Q/K/V, merged up/gate experts for
  MoE), falling back without them if a model refuses.
- **🔑 API keys for cece:** `cece api-keys create|revoke` and Settings → API keys; hashed, constant-time, revocable at
  once. With keys the API can listen on your network.
- **🧩 Auto-connect coding tools:** if Claude Code, Codex, OpenCode, Aider or Continue are installed, the installer
  connects them as an extra option (`cece-claude`, `codex --profile cece`…); their default stays.
- **⚙️ Settings in one place:** engine (auto, mixto, magnitude, magnitude-solo, ik, cece, llama), reader and GPU backend
  (cuda, nvdriver, vulkan, metal, rocm, sycl, cpu) as cards in the redesigned panel.
- **🔄 Updating updates everything:** `cece update program` or Settings → Update now rebuilds the engine, the app and the
  panel and reopens the app.
- **📱 Phone:** an Android app of our own (`cece.apk`, built by the CI, release `android-latest`), the phone page links to
  it, and in Termux the phone itself becomes a Cece server (library on the phone's storage, starts with Termux:Boot).
- **💪 ARM64:** Windows on ARM, Linux ARM64 and Android (Termux); CI runs on ARM64 too.
- **🌍 English:** the program, the panel, the phone page, the installers and the docs; commands and options in English
  (`serve`, `install`, `--engine`, `/new`, `/think`…), with the Spanish names kept as aliases.
- **🔒 Security:** the panel token only goes to this computer (it used to reach anyone on the network when the API
  listened there); pairing a phone pauses after 5 wrong codes; `/metrics` needs a key from other computers; the panel
  token is compared in constant time; the phone library never deletes Android's own folders and a sibling folder with
  the same prefix is no longer «inside».

## 🎬 4.9: el móvil como Jellyfin · 🧱 todo se instala solo · 🦀 nvdriver desde el instalador

- **🎬 Ver en el móvil cualquier película o serie:** lo que el navegador del móvil no sabe reproducir (MKV, AVI, HEVC…)
  se convierte al vuelo en el PC a MP4 por trozos, con el codificador de la gráfica si funciona (NVENC en NVIDIA, Quick
  Sync en Intel, AMF en AMD, VideoToolbox en Mac; se prueba una vez) o x264 en la CPU; con barra para saltar (se pide
  desde ese segundo) y como mucho 3 a la vez. Si un MP4 no se puede ver directo, se convierte solo.
- **💬 Subtítulos:** los `.srt` y `.vtt` de al lado del vídeo («Capítulo 1.srt», «Capítulo 1.es.srt»…) y las pistas de
  dentro del MKV (con ffprobe), en WebVTT y corridos al saltar.
- **🧱 Windows, solo:** el instalador pone ffmpeg (winget) y la regla del firewall para el puerto del móvil (8090, solo
  para cece-local-ai-run.exe, en redes privadas y públicas: un móvil haciendo de punto de acceso suele ser «pública»;
  pide permiso de administrador una vez). El panel (**📱 Móvil**) avisa si la red es pública o falta la regla, con un
  botón para ponerla, y si falta ffmpeg.
- **🐧🍎 Linux y macOS:** el instalador pone ffmpeg (el gestor de paquetes o Homebrew).
- **🦀 nvdriver desde el instalador:** `./instalar.sh nvdriver` baja nvdriver (versión fijada), pone las cabeceras del
  núcleo y ejecuta su `install.sh` (firma para Secure Boot incluida); antes pregunta, porque cambia el driver de la
  gráfica (`CECE_NVDRIVER=si` para no preguntar). Se quita con su `uninstall.sh`.
- Pruebas nuevas: subtítulos (y corridos), información del vídeo (duración, subtítulos de al lado) y un MKV convertido
  al vuelo.

## 📱 4.8: Cece en el móvil · 🧩 elegir CUDA, Vulkan o nvdriver

- **📱 El móvil por la Wi-Fi** (Android 8 o más, o cualquier móvil con navegador; nada que instalar en él), dentro de
  la app y de `cece servir`: chat en directo, tareas para la IA (el agente que controla el PC), abrir apps del PC (o
  una web), instalar modelos y elegir el de por defecto, una consola en cmd o PowerShell 5.1 (bash en Linux y macOS) y
  una biblioteca para películas, series, música, vídeos, fotos y documentos: verlos y oírlos con saltos (Range),
  subirlos desde el móvil, carpetas y papelera.
  - Se vincula en **📱 Móvil** del panel del PC con un QR o un código de 6 cifras (una vez, cambia cada 10 minutos y
    tras 5 fallos); cada móvil tiene su llave (cookie solo para esa web) y se puede quitar. Sin vincular no responde a
    nada; solo abre las apps de la lista o webs; la biblioteca no deja salir de su carpeta; los POST piden JSON.
  - Escucha en la red de casa en el puerto 8090 (`cece config movil-puerto`); `cece config movil no` lo apaga y
    `cece config biblioteca RUTA` cambia la carpeta de la biblioteca (`UserAndChats/biblioteca`).
  - Idea de homedroid (que convierte un móvil en servidor), al revés y hecho aquí: el servidor es el PC.
- **🧩 Gráfica NVIDIA: CUDA, Vulkan o nvdriver.** `cece config backend nvdriver` (o `./instalar.sh nvdriver`) usa CUDA
  sobre nvdriver, el driver del núcleo de Linux en Rust (github.com/nvdriver/nvdriver). Cece no instala el driver (cambia
  el de la gráfica y aún está empezando): si su módulo no está cargado, avisa y sigue con el de NVIDIA. En Windows y
  macOS no existe: se avisa y sigue como siempre. `cece equipo` dice qué driver de NVIDIA hay.
- Pruebas nuevas: el móvil de punta a punta (vincular, nada sin vincular, código de un solo uso, chat en directo,
  consola, apps, biblioteca con subida, Range, nada fuera de ella, borrar, quitar el móvil).

## 🎨 4.7: el agente crea imágenes, audio, vídeos y PDF · 📁 maneja archivos en cualquier carpeta

- **🎨 `generar`:** el agente crea archivos multimedia y los guarda donde quiera (o en `UserAndChats/agente/generado`):
  - *imagen con IA* de una descripción: Stable Diffusion en tu equipo (stable-diffusion.cpp, si está: `CECE_SD` y un
    modelo en `modelos/imagen`, o `CECE_SD_MODELO`), o la API de OpenAI (`gpt-image-2`) o de Google
    (`gemini-3.1-flash-image`) con tu clave;
  - *imagen dibujada* por el propio modelo en SVG o HTML (iconos, logos, diagramas, gráficas, carteles…), pintada con un
    navegador oculto aparte del suyo; PNG (también transparente) o JPG;
  - *audio*: la voz de un texto con la del sistema (Windows, `say` en macOS, `espeak-ng` en Linux) o la de OpenAI;
  - *vídeo*: una animación HTML/CSS/JS grabada fotograma a fotograma con un reloj virtual (cada fotograma sale exacto
    aunque capturarlo tarde) o un pase de imágenes, con audio; MP4, WebM o GIF con `ffmpeg`;
  - *PDF* de un documento en HTML.
  Si el modelo ve imágenes, ve lo que creó (y un fotograma de los vídeos) para comprobarlo.
- **📁 `archivos`:** crear carpetas, copiar (carpetas enteras), mover y renombrar, borrar e info, en cualquier sitio del
  equipo. Borrar no borra del todo: lo lleva a la papelera de Cece (`UserAndChats/agente/papelera`), de donde se puede
  recuperar; la raíz de un disco y tu carpeta personal entera no los toca.
- **`escribir_archivo`** también escribe archivos binarios (en base64).
- Pruebas nuevas en los tres sistemas: carpetas y archivos, imágenes dibujadas, PDF, vídeo de una animación (con el
  reloj virtual), pase de imágenes, voz del sistema y por la API (imagen de OpenAI y de Google, voz de OpenAI).

## 🤖 4.6: el agente en directo y sin límites, como Skydive · 🌐 webs por dentro · 👓 la pantalla en texto · 🔁 sin bucles

- **👓 `leer_pantalla`: la pantalla en texto.** Los botones, campos, enlaces, menús y pestañas de la ventana de delante
  con su nombre, su valor y **el punto donde pulsar** (Windows: UI Automation; macOS: Accesibilidad), más todo el texto
  que se ve con su posición (OCR: el de Windows, Vision en macOS y tesseract en Linux, que el instalador pone). Las
  posiciones son las de la captura: sirven tal cual para `raton`.
- **👁 En directo también sin visión:** a los modelos que no ven imágenes (el motor propio, por ejemplo), tras cada
  clic, tecla, app abierta o ventana enfocada les llega «la pantalla ahora» en texto, sin otra vuelta. `pantalla`
  también la añade. Antes, sin visión, solo veían la lista de ventanas.
- **⚡ `acciones`:** varios pasos de ratón, teclado, ventanas, abrir y esperar en una sola llamada (clic → escribir →
  Enter) y un vistazo al final. Se para en el primer error o con el freno.
- **🌐 `navegador`:** maneja Chrome, Edge, Chromium o Brave por dentro (protocolo DevTools, sin nada que instalar):
  abrir webs o archivos (o buscar si no es una dirección), leer la página con sus elementos numerados y el texto,
  pulsar y escribir por número o por nombre (con Enter), teclas y atajos, bajar/subir, atrás/adelante/recargar,
  esperar a un texto, JavaScript, pestañas y capturas (si el modelo ve). Usa su propio perfil
  (`UserAndChats/agente/navegador`), aparte del tuyo; `CECE_NAVEGADOR` elige el programa y `CECE_NAVEGADOR_OCULTO=1`
  lo abre sin ventana.
- **📷 `camara`:** una foto con la webcam (`ffmpeg`: DirectShow, AVFoundation o V4L2) en `UserAndChats/agente/fotos`;
  el modelo la ve si tiene visión.
- **🔓 Libertad total:** el agente ya no tiene límite de pasos (antes, 400): trabaja solo hasta acabar y comprobar la
  tarea. Lo paran `Ctrl+C`, el ratón en la esquina de arriba a la izquierda o el vigía de abajo.
- **🔁 Ya no se queda repitiendo lo mismo:**
  - *Vigía de bucles* en todos los motores (el propio, ik_llama.cpp, Magnitude, llama.cpp y las API): si el modelo
    escribe el mismo trozo una y otra vez, se corta al momento y en el historial queda una sola copia (si relee su
    bucle, lo sigue). Solo salta con repeticiones exactas y largas; el texto y el código normales no lo tocan.
  - *Vigía de acciones* en el agente: si repite la misma acción (un clic 3 píxeles al lado cuenta igual) o va y vuelve
    entre dos sin avanzar, a la 3.ª vez se le avisa que cambie de forma; a la 8.ª se para y te lo dice.
  - *No olvida la tarea:* desde el 4.º paso, cada resultado lleva un recordatorio de tu tarea (solo el último).
  - *Solo la última vista:* de la pantalla en texto y de las páginas web solo queda la última; las viejas se quitan.
- **⚡ Más rápido en tareas largas:** sin vistas viejas el contexto se llena mucho menos (cada vista son cientos o miles
  de tokens): escribe más deprisa (menos contexto que atender en cada token) y casi no hace falta compactar. La vista en
  texto tampoco repite el texto que ya dicen los botones.
- Pruebas nuevas en los tres sistemas: el navegador con una página de verdad (escribir, pulsar, Enter, js, pestañas y
  la captura), el OCR de esa captura, `acciones` y `leer_pantalla` en el guion del agente, la pantalla en texto
  (UI Automation en Windows), los vigías y un modelo que se queda repitiendo (se corta y queda una copia).

## 🌋 4.5: Magnitude · 📖 diccionario Engram · 🐧🍎 la app en Linux y macOS · lee ik_llama.cpp, escribe el propio

- **🔀 Lee ik_llama.cpp, escribe el motor propio, siempre.** Antes, dos ajustes mandaban los modelos a llama.cpp sin
  decirlo en `servir` ni en la app: `precision estricta` (calculaba todo llama.cpp) y los modelos con visión (`mmproj`,
  como Qwen3.5 4B). Ahora:
  - `precision estricta` solo deja la memoria K/V en 16 bits; sigue leyendo ik_llama.cpp y escribiendo el propio (el
    mismo texto exacto que llama.cpp, con `--motor llama`);
  - un modelo con visión que el motor propio sabe ejecutar lo escribe el propio (aún no ve imágenes); para que vea,
    `cece config vision si` (lo calcula entero Magnitude o ik_llama.cpp);
  - si ik_llama.cpp no puede leer un modelo, lee el propio: llama.cpp ya no lee nunca el prompt (solo con `--leer llama`);
  - `servir` y la app dicen al cargar quién lee y quién escribe («🔀 lee ik_llama.cpp, escribe el motor propio»).
- **🐧🍎 Cece, la app, en Linux y macOS** (como la de Windows): una ventana con el panel, sin navegador, que arranca el
  motor sola, lo para de forma ordenada al cerrarla, solo deja una abierta (la segunda trae la primera delante), dice por
  qué si el motor no arranca (con «Reintentar») y abre los enlaces de fuera en el navegador.
  - Linux: GTK + WebKitGTK; el instalador pone `libwebkit2gtk-4.1-dev` si falta y la deja en el menú de aplicaciones.
  - macOS: Cocoa + WKWebView; el instalador crea `~/Applications/Cece.app` con su icono; menú con Cmd+C, Cmd+V y Cmd+Q.
  - `cece app` la abre en los tres sistemas (antes, en Linux y macOS, una ventana de Chrome).

- **🌋 Magnitude** ([magnitudedev/magnitude](https://github.com/magnitudedev/magnitude), Apache 2.0) como motor. Reparte el
  modelo entre la gráfica, la RAM y el SSD (los expertos más usados en la gráfica, los siguientes en la RAM y el resto en
  el SSD, y trae antes de tiempo los que van a hacer falta), afina sus núcleos para tu chip la primera vez y usa la
  NVIDIA **sin el CUDA Toolkit** (también Vulkan y Metal). El instalador lo compila de su código (el commit fijado,
  `20d0514`) con Rust como `cece-magnitude`, con su licencia al lado; si no hay Rust o no compila, sigue ik_llama.cpp.
  - Orden en `auto`: el motor propio; **Magnitude** para los modelos con tabla Engram y para lo que el propio no sabe y
    Magnitude sí (Qwen 3.5/3.6/4, Gemma 4, Llama, GLM 5, DeepSeek V4.1, LFM2, Nemotron…); ik_llama.cpp para lo demás;
    llama.cpp de respaldo. Si Magnitude no puede con un modelo, sigue ik_llama.cpp.
  - `--motor magnitude` lo pide; `cece config magnitude no` lo deja de lado. Chat, `bench` y `servir` (panel y API).
  - Se arranca en `127.0.0.1` con un puerto libre, se para al salir, se vuelve a arrancar si se cierra y prueba solo con
    la CPU si con la gráfica no puede. Su visión (`mmproj`), su MTP y los borradores DFlash de la carpeta del modelo.
- **📖 Engram de verdad en el SSD:** la tabla Engram de Qwen4 y DeepSeek V4.1 (n-gramas → filas) es un diccionario
  enorme: Magnitude la deja en el SSD y lee solo las filas de cada token. Con ik_llama.cpp y gráfica, esa tabla se queda
  también en el SSD (mmap) en vez de ocupar la VRAM.
- **📖 Diccionario Engram para todos los modelos:** lo que escribes en los chats, lo que responde, los archivos que el
  agente lee o escribe, sus resultados y tus documentos (RAG) se guardan como texto en `engram/` (como mucho 16 MB, lo
  más nuevo se queda) con un índice de n-gramas de bytes (64, 32 y 12 bytes). Mientras **cualquier modelo** escribe, se
  busca el final de lo escrito y lo que vino detrás la última vez se le propone como borrador; el modelo lo comprueba de
  una vez. Si coincide (un nombre de función, una ruta, el código que acaba de leer, una frase que repites) va más rápido;
  si no, se descarta: **el texto es siempre el mismo**. Al ser texto, vale para todos los modelos (cada uno lo trocea con
  su tokenizador):
  - llama.cpp: propone cuando su especulativa no tiene nada (si apenas acierta, solo lo prueba de vez en cuando);
  - motor propio: cuando los n-gramas de la tarea proponen menos;
  - ik_llama.cpp: lo más reciente le llega como corpus de su borrador por sufijos (antes de su MTP o DFlash).
  - `cece engram` (estado), `cece engram aprender CARPETA` (tu código o documentos; salta binarios, `.git`,
    `node_modules`…), `cece engram buscar "texto"` (qué propondría), `cece engram borrar`, `cece config engram no`.
    `--sin-especulativa` también lo apaga.
- Comprobado en la CI de los tres sistemas, con Magnitude compilado en los tres y la app abriéndose, respondiendo y
  parando el motor de forma ordenada en los tres: Windows 300 pruebas, Linux 290 y macOS 285, sin fallos ni avisos.

## 🪟 4.4: Cece, la app de Windows · Qwen4 de verdad con ik_llama.cpp · CUDA para NVIDIA

- **🪟 Cece (`cece-app.exe`):** una app con ventana para Windows. Doble clic y abre el panel (chat, modelos, agentes,
  descargas, monitor) en su propia ventana con WebView2, sin navegador. Arranca el motor (`servir`) en segundo plano con
  una pantalla de espera; si no arranca, enseña por qué (el final de su registro) con «Reintentar». Al cerrarla para el
  motor **de forma ordenada** (nueva ruta `POST /api/apagar`, solo con el token del panel: guarda el contexto en el disco).
  Una sola a la vez, recuerda el tamaño y la posición, barra de título oscura, icono propio en la bandeja (abrir en el
  navegador, carpeta de modelos, registro del motor, reiniciar, salir), los enlaces de fuera van al navegador y vigila si
  el motor se cierra. Si ya hay un `cece servir` en el 8080, lo usa. Sin el runtime de WebView2, abre el navegador.
  El instalador la deja en el menú Inicio y en el escritorio («Cece»). `cece app` la abre desde la terminal (en Linux y
  macOS, el panel en una ventana propia de Chrome, Chromium o Edge). El panel tiene ya su icono.
- **🐞 Qwen4 no arrancaba con ik_llama.cpp:** antes de elegir el motor se comprobaba con llama.cpp si podía abrir el
  modelo, y Qwen4 trae un tokenizador nuevo («qwen4») que llama.cpp b12931 no conoce, aunque ik_llama.cpp sí. Ahora, si
  llama.cpp no puede, lo ejecuta ik_llama.cpp directamente, y el mensaje dice el motivo real (antes decía siempre «no
  reconoce la arquitectura»). Probado con el Qwen4 35B-A3B (UD-IQ1_S) real en un PC con 16 GB de RAM: carga en ~25 s
  con la CPU, especulativa MTP del propio modelo (acepta ~60 %), unos 9 tok/s escribiendo.
- **⚡ ik_llama.cpp, mejor:**
  - su caché de prompts en la RAM tenía 8 GB de serie: ahora un octavo de la RAM (como mucho 4 GB);
  - si su servidor se cierra (falta de memoria…), se vuelve a arrancar solo antes de la siguiente respuesta;
  - el nivel de razonamiento llega también como `reasoning_effort` (low, medium, high) a las plantillas que lo usan (Qwen4);
  - corre en su carpeta de registros (antes intentaba escribir `llama.log` donde no podía);
  - la gráfica solo si se compiló con CUDA (marca `cece-ik-servidor.gpu`); si no, lo dice y cómo arreglarlo.
- **🟩 CUDA para NVIDIA:** ik_llama.cpp solo usa la gráfica con CUDA (no mantiene Vulkan). Con una NVIDIA y sin el CUDA
  Toolkit, el instalador de Windows pregunta si lo instala con winget (unos 3 GB). `-SinCuda` o `CECE_SIN_CUDA=1` para no.
- Comprobado en la CI de los tres sistemas: Windows 280 pruebas (la app se compila, arranca su motor y al cerrarla lo para
  de forma ordenada), Linux 261 y macOS 256, sin fallos ni avisos.

## ⚡ 4.3: ik_llama.cpp entero · 👁 ve imágenes, archivos y la pantalla en directo · 🩹 instalación de Qwen4

- **🩹 Arreglado: Qwen4 35B-A3B no cargaba** («dflash requires ctx_other to be set»). Su repo publica, junto al modelo,
  el borrador DFlash (`dflash-Qwen4-35B-A3B-Q4_K_M.gguf`, 0,2 GB) y el instalador lo tomaba por una cuantización y lo
  instalaba **en vez del modelo**. Ahora los archivos que acompañan al modelo (borradores DFlash, EAGLE3 y DSpark, cabezas
  MTP sueltas, `mmproj`, imatrix) nunca cuentan como el modelo, y una instalación rota se **repara sola** al volver a
  instalar (`cece instalar qwen4-35b-a3b`: borra lo que bajó mal y baja el modelo de verdad). Abrir un borrador suelto
  dice qué es y qué hacer, en vez del error de llama.cpp.
- **⚡ ik_llama.cpp entero:** lo que el motor propio aún no sabe ejecutar (Qwen4, Gemma 4, Phi…) y los modelos con visión
  ya no van con llama.cpp: los **lee y escribe ik_llama.cpp**. Va en su propio programa (`cece-ik-servidor`, su
  llama-server, con su ggml estático para no chocar con llama.cpp), que el programa arranca en `127.0.0.1` con un puerto
  libre y para al salir (en Windows, también si se cierra de golpe). Con la gráfica si se compiló con CUDA (`--fit` reparte
  lo que cabe), su `mmproj` (ve imágenes) y su especulativa: **MTP** del modelo o un **borrador DFlash** de su carpeta. Si
  no arranca así, prueba sin especulativa y después solo con la CPU; si no puede con el modelo, sigue llama.cpp.
  `--motor ik` lo pide a mano. Chat, `bench` y `servir` (panel y API).
- **👁 Instalar con visión:** al instalar un modelo cuyo repo tiene `mmproj-*.gguf`, se baja también (F16 si lo hay) a su
  carpeta. Los modelos ya instalados lo completan al volver a ejecutar `cece instalar NOMBRE`. Nuevos en el catálogo:
  `qwen3.5-9b`, `qwen3.5-4b`, `gemma-4-12b`, `qwen3-vl-8b`. `--sin-vision` para no bajarlo.
- **👁 Ver imágenes, archivos y la pantalla:**
  - chat: `/imagen RUTA [pregunta]`, `/archivo RUTA` (texto, código, PDF con `pdftotext`, o una carpeta), `/pantalla`,
    `/directo` (una captura nueva con cada mensaje), `/adjuntos [quitar]` y **arrastrar un archivo** a la terminal;
  - panel: 📎 (también arrastrar y pegar), 🖥 y «en directo»; las imágenes se ven en el historial;
  - API: imágenes en `/v1/chat/completions` (`image_url` con `data:`), `/v1/messages` (`image` en base64, y documentos
    de texto) y `/v1/responses` (`input_image`), también dentro de los resultados de herramientas;
  - modo agente: **en directo**, tras cada clic, tecla, app abierta o ventana enfocada le llega una captura nueva (una vuelta
    menos por acción); `leer_archivo` de una imagen se la enseña y de un PDF le da el texto.
  - Van al modelo las 4 imágenes adjuntas más recientes y la última captura (cada imagen ocupa cientos o miles de tokens,
    que ahora se cuentan al ver si el chat cabe). Si el modelo no ve, le llega una nota. Por API, cada imagen con su tipo
    (antes todas iban como PNG).
- **🐞 Errores arreglados:**
  - visión local: si una imagen no se podía leer, se quitaba la marca de otra (las imágenes se corrían);
  - visión local con modelos de memoria recurrente (Qwen3.5, Qwen4…): ya funciona (al volver atrás en la memoria podía caer
    a mitad de una imagen);
  - «delegar» del servidor: un emisor sin padre podía cerrar el programa (lo vio cppcheck);
  - plantillas jinja: una posición sin valor inicial.
- Comprobado: la suite entera con AddressSanitizer y UBSan (221 pruebas, sin un solo aviso de memoria) y en la CI de los
  tres sistemas, que ya compila también `cece-ik-servidor`: Windows 275, Linux 259 y macOS 254 pruebas, sin fallos ni avisos.

## 🔎 4.2.1: revisión para Windows, macOS y Linux

- **🍎 macOS: el lector ik_llama.cpp ya funciona** (Apple Silicon). No compilaba porque el clang de Apple no anuncia
  `dotprod` y ik_llama.cpp no activaba sus núcleos ARM; ahora se le dice. En la CI de Mac: compila y da el mismo texto.
- **🪟 Windows:**
  - rutas en UTF-8 (usuario o modelos con acentos o caracteres de otros idiomas);
  - salida en UTF-8 de la terminal del agente, de PowerShell y de Python (antes, acentos rotos);
  - al cortar una orden por tiempo o con Ctrl+C se corta también todo lo que lanzó (un «job», como el grupo de procesos en
    Linux y macOS);
  - los programas que lanza ya no se quedan con la entrada de tu terminal;
  - también compila con MinGW.
- **🐧 Linux Wayland:** el agente ve la pantalla con grim (Sway, Hyprland), spectacle (KDE) o gnome-screenshot (GNOME) y
  usa el ratón y el teclado con ydotool. El instalador pone libXtst si falta (X11).
- **🍎 macOS:** las capturas, en PNG y en la carpeta temporal del usuario.
- **Pruebas nuevas en los tres sistemas:** captura de la pantalla y ratón de verdad (Linux con pantalla virtual, Windows y
  macOS con su escritorio). Resultado: Windows 264, Linux 248 y macOS 243 pruebas, sin fallos ni avisos.
- Comprobado también aquí: el programa entero compila para Windows (MinGW) y el motor propio y el lector ik_llama.cpp,
  para ARM64 (Linux).
- CI con Node 24 (setup-python@v6, setup-node@v5).

## 🤖 4.2: el agente controla el equipo · 🎯 el adivino aprende de la tarea

- **🤖 Modo agente = la IA controla tu equipo** (`cece agente`, `cece chat --modo agente`, o el agente `operador` del
  panel). Ve la pantalla, mueve el ratón, escribe, usa atajos, maneja ventanas, abre apps, archivos y webs, usa la terminal
  (también en segundo plano) y lee, escribe y edita archivos en cualquier carpeta. **No pide permiso para nada; solo puede
  hacerte preguntas.** Windows (GDI + SendInput), macOS (CoreGraphics; con los permisos de Accesibilidad y Grabación de
  pantalla que da el sistema) y Linux (X11 con XTest, cargados al usarse; Wayland con `grim` y `ydotool`).
- 🛑 Freno: `Ctrl+C` o el ratón a la esquina de arriba a la izquierda (corta también la orden que esté corriendo). 📝 Registro
  de todo lo que hace en `UserAndChats/agente/registro-FECHA.txt`; capturas en `UserAndChats/agente/capturas`.
- **👁 Visión:** las capturas van al modelo como imagen (solo la última, para no llenar el contexto). Por API: OpenAI,
  Anthropic y Google. Local: llama.cpp con el proyector `mmproj-….gguf` del modelo (biblioteca mtmd de llama.cpp, sin
  tocarla); lo leído, imágenes incluidas, se reutiliza en el turno siguiente. Sin visión, recibe ventanas y posiciones.
- El modo agente ya no cambia cómo se reparten los expertos en la gráfica (era un malentendido): los activos se turnan.
- **🎯 Adivino de tokens por tarea:** la escritura especulativa cuenta, para cada secuencia de 1 a 4 tokens de toda la
  conversación, qué vino después y cuántas veces, y propone lo más usado en la tarea (antes: solo los últimos 4096 tokens).
  Simulado con una tarea real (leer un archivo de código y reescribirlo con cambios): **3,99 tokens por paso frente a 1,73**.
  El texto sale igual (se comprueba siempre).
- Las órdenes con tiempo límite ya se cortan aunque no paren de escribir.
- Pruebas nuevas: agente en la terminal (con pantalla virtual Xvfb: captura, ratón, teclado y ventanas), operador en el panel
  (con su pregunta), y visión con un proyector de prueba (`scripts/crear_mmproj_prueba.py`).

## ⚡ 4.1.1: ik_llama.cpp lee a ~890 tok/s, también con varias conversaciones

- **RoPE en caché** en ik_llama.cpp: los senos y cosenos se calculan una vez, no en cada lectura (~6 % más rápido,
  medido en 3 rondas alternas; THP, fijar los hilos o juntar Q/K/V no mejoraban).
- **Sin esperas tontas:** el vigía de Ctrl+C mientras lee dormía 20 ms y había que esperarle al acabar; ahora se le
  despierta al momento.
- Prompt de 512 tokens (MoE de 1 GB, 2 núcleos): **696–746 → 869–910 tok/s** de media en el programa.
- **El lote de conversaciones (`servir --paralelo`, `bench --a-la-vez`) también lee con ik_llama.cpp** (antes, el motor
  propio a ~440 tok/s). Se lee por orden de llegada, así que su caché sigue a la misma conversación y no relee nada.
  Mientras otras escriben, lee trozos de al menos 128 tokens. Primer token con 1 / 2 / 4 a la vez: **0,70 / 0,80 / 2,55 s**
  (antes 1,38 / 1,41 / 3,57 s).

## ⚙️ 4.1: motor más eficiente, escalable y fiable

- **🧠 Memoria K/V que crece según hace falta.** Antes cada conversación reservaba todo su contexto al empezar; ahora crece a
  trozos (la mitad más cada vez) hasta el contexto. MoE de 1 GB con 32k de contexto: **3222 → 2222 MB** de RAM al abrirlo.
  Con `--paralelo N` cada hueco solo ocupa lo que usa, así caben más conversaciones.
- **🔗 Prefijo compartido entre conversaciones.** Si una petición nueva empieza igual que otra que ya está en un hueco (las
  mismas instrucciones de sistema, el mismo documento), copia su memoria K/V en vez de leerlo otra vez. Medido: la segunda
  leyó **10 tokens de 656**. (Con capas recurrentes no se puede y lee todo.)
- **⏱️ Lectura del prompt que no frena a las demás.** Mientras otras conversaciones escriben, el trozo de prompt que se lee
  entre paso y paso se ajusta a lo que tarda un paso (de 32 a 512 tokens).
- **🚥 Sobrecarga controlada.** Con más de `--cola N` peticiones con un modelo (32 de serie, ajuste `servir-cola`) responde
  `503` con `Retry-After` en vez de hacer esperar sin fin.
- **🔌 Cortes.** Si el cliente se va mientras se lee su prompt en el lote, se deja de leer y el hueco queda libre.
- **⏹ Parada ordenada.** Ctrl+C (o SIGTERM) en `servir`: deja de aceptar peticiones (503), corta las que van, descarga los
  modelos en orden y sale con código 0. Otra vez Ctrl+C: salida inmediata.
- **📈 `/metrics`** en el formato de Prometheus (peticiones, rechazadas, tokens, lote, adivino, contextos en RAM, CPU, RAM y
  VRAM) y **`/health`** con el estado de cada modelo.
- **🚦 `bench --a-la-vez 1,2,4,8`**: tok/s con varias conversaciones a la vez; se apunta en el perfil del equipo. Aquí (2
  núcleos, MoE de 1 GB, 64 de prompt + 48 de respuesta): 1 → 45, 2 → 70, 4 → 88, 8 → **102 tok/s** en total.
- Pruebas nuevas: carga con 12 clientes a la vez (cola 6, algunos se van a medias), parada ordenada, `/metrics`, escalado y
  lote de conversaciones = Charla con prefijo compartido.

## 🌐 4.0: entorno de ejecución de IA local

- **`cece servir`**: API local compatible con **OpenAI** (Chat Completions y Responses) y **Anthropic** (Messages), con
  streaming, herramientas y razonamiento; **panel web** (monitor de CPU, RAM, VRAM y tok/s, chat, modelos y cuantizaciones,
  descargas, historial, ajustes, memoria, agentes, documentos e integraciones).
- **`cece integrar`**: Claude Code, Codex, OpenCode y VS Code (Continue) apuntando al servidor local.
- **🤖 Agentes** con su modelo, instrucciones y herramientas (código, archivos, documentos, memoria y `delegar` entre ellos),
  con permiso desde el panel; **🧭 router** que elige el modelo según la tarea.
- **📚 RAG** sin internet (BM25) sobre carpetas, archivos y textos.
- **🚦 Lote continuo** (`--paralelo N`): varias conversaciones escriben juntas en el motor propio, con los mismos tokens que de
  una en una. MoE de 1 GB, 3 a la vez: ~111 tok/s en total (de una en una, ~61).
- **🧠 Caché de contexto por conversación** en el servidor: la memoria K/V de cada conversación espera en la RAM.
- **📊 Perfil de rendimiento** por equipo (`rendimiento.json`) y métricas del adivino y de la cocina en el panel.
- Arreglado: dos chats guardados en el mismo segundo se pisaban (ahora el segundo lleva «-2»).
- Detalle: [SERVIDOR.md](SERVIDOR.md).

## 🔮 3.13: adivino que lee menos del SSD

- **Lo mal adivinado ya no se lee.** Si la capa llega antes de que se empiece a leer un experto adivinado y no lo usa,
  se quita de la cola y su sitio queda libre.
- **Primero lo seguro.** Los expertos que elegiría el enrutador van delante en la cola y los dudosos detrás, así los que
  casi seguro se usan llegan antes.
- **Medido en la máquina de pruebas** (2 núcleos, sin gráfica):

  | Modelo | Escribe antes | Escribe ahora | Leído del SSD |
  |---|---|---|---|
  | mini-Kimi de 8,8 GB (no cabe en la RAM) | ~8,0 tok/s | **~8,6 tok/s** | −7 % |
  | MoE de 1 GB con 255 MB de caché de expertos | ~79 tok/s | **~84 tok/s** | −5 % |

  El texto sale igual (misma huella).
- Probado y descartado por ir a peor aquí: adivinar la primera capa con el propio token, adivinar en los lotes de la
  escritura especulativa y echar antes de la caché lo mal adivinado (más lecturas del SSD).
- README nuevo, más corto; el detalle de cada versión está aquí.

## 🔧 3.12.1: revisión y arreglos

- Al cerrar, los pesos que el motor propio subió a la gráfica se liberan antes de cerrarla (antes se quedaban sin
  liberar hasta salir del programa), y también la tubería de la activación de los expertos.
- Revisado con AddressSanitizer, UndefinedBehaviorSanitizer y LeakSanitizer (chat con los dos motores, modo chat y
  agente, borrador propio, escritura especulativa, núcleo Q4_K y compactación): sin errores ni fugas.
- Avisos de licencias al día (Hermes Agent y ik_llama.cpp) y lista de archivos completa.

## 🤖 3.12: modo chat y modo agente

Cómo reparte el motor propio los expertos entre la gráfica y la RAM (`--modo chat|agente`, o
`cece-local-ai-run config modo agente` para dejarlo puesto):

- **💬 chat** (lo normal): los expertos activos de cada token se turnan en la gráfica, y los que no se usan esperan en
  la RAM. Es lo que había hasta ahora.
- **🤖 agente**: la VRAM se llena desde el principio con los expertos que más usa ese modelo en tus tareas (el perfil
  de otras veces). Se quedan ahí: lo que decide quién sigue en la gráfica recuerda 8 veces más tiempo, así que no se
  cambian por uno que sale una vez. Los activos que no estén entran si son más usados que alguno de los de dentro. Lo
  que no cabe, en la RAM.
- En la gráfica de software de la máquina de pruebas, con un prompt corto, el modo agente subió menos expertos por
  token (119 frente a 165). La diferencia real se ve en tareas largas con gráfica de verdad.

## 🗜 3.11: compactación como Hermes Agent y contexto en la RAM

- **Compactación de la conversación** (adaptada de [Hermes Agent](https://github.com/NousResearch/hermes-agent), de
  Nous Research, licencia MIT): cuando la conversación casi no cabe en el contexto (más del 85 % con lo que se guarda
  para responder), ya no se olvidan los mensajes antiguos. El propio modelo los resume con una estructura fija (tarea
  pendiente, objetivo, preferencias, lo hecho, estado, decisiones, errores y datos exactos). Los mensajes recientes se
  quedan tal cual y el resumen se actualiza en cada compactación, sin rehacerlo.
  - El resumen va en las instrucciones de sistema marcado como «solo referencia», para que el modelo responda solo al
    último mensaje.
  - Si el modelo no consigue resumir, se usa un resumen de respaldo hecho sin él.
  - `/compactar` lo hace en el momento.
  - El chat se guarda entero: solo cambia lo que ve el modelo.
- **Contexto en la RAM mientras el programa está abierto:** al cambiar de chat (`/nuevo`, `/abrir`), el contexto del
  que dejas se queda en la RAM y no se escribe en el disco. Al cerrar, todos van al disco, y al volver a abrir el
  programa se leen de ahí. Si un contexto no cabe en un tercio de la RAM libre, va al disco directamente.

## ⚡ 3.10.1: ik_llama.cpp lee con sus pesos reordenados

- Si sobra RAM (el modelo cabe dos veces y algo, la misma regla que ya usaba llama.cpp), ik_llama.cpp lee con una
  copia de los pesos reordenada para sus núcleos. Esa copia ocupa en RAM lo mismo que el modelo, así que con modelos
  grandes no se hace. `CECE_IK_SIN_REORDENAR=1` la apaga.
- **Medido en la máquina de pruebas** (2 núcleos, MoE de prueba de 1 GB, prompt de 512): la lectura pasa de ~610 a
  ~700–720 tok/s. ik_llama.cpp solo llega a ~780; el resto es pasar la memoria al motor propio y que este calcule el
  último token.

## ⚡ 3.10: borrador propio y núcleo Q4_K más rápido

- **Borrador propio** (modelos MoE sin capas recurrentes: Qwen3 MoE, DeepSeek/Kimi, Mixtral…): cuando lo ya escrito no
  da pistas, el mismo modelo propone los tokens siguientes con 3 de cada 8 expertos y solo con los tokens probables (los
  de la conversación y los 8192 más frecuentes). Después, el modelo entero los comprueba todos de una vez. El texto sale
  igual, token a token.
- **Solo cuando compensa:** mide cuánto tarda de verdad cada token con el borrador y sin él, y solo lo usa si va más
  rápido. Cada 32 tokens lo vuelve a probar, porque el texto cambia. `--especulativa ngram` lo apaga.
- **Núcleo Q4_K:** las escalas de cada bloque se sacan sin pasar por la pila. Calcula ~40 % más por núcleo y da el
  mismo resultado bit a bit.
- **Medido en la máquina de pruebas** (2 núcleos, sin gráfica, el MoE de prueba de 1 GB): escribe a ~62–66 tok/s, igual
  que antes. Allí manda la RAM: lee 26 GB/s y cada token necesita 266 MB. El borrador acierta el 95 %, pero allí no
  compensa (cada borrador cuesta 0,4 tokens, y comprobar 4 tokens cuesta como 1,6), así que no lo usa. Con más núcleos,
  más RAM por segundo o la gráfica, sube la velocidad. Para saberla en tu equipo: `cece-local-ai-run bench <modelo>`.

## 🔀 3.9.1: ik_llama.cpp lee todos los tokens y el motor propio escribe todos

- **Es lo normal** (`--leer ik`, sin poner nada): ik_llama.cpp lee todos los tokens de cada prompt, también los
  mensajes cortos, y el motor propio escribe todos los de la respuesta. `--leer auto` vuelve a elegir el más rápido;
  `--leer cece` hace que lea el propio.
- **Más modelos:** además de Qwen, Llama y Mistral, ahora intenta DeepSeek/Kimi (MLA: se pasa la K comprimida) y los
  Qwen híbridos (Qwen3-Next, Qwen3.5/3.6: también el estado de sus capas recurrentes).
- **Comprobado con cada modelo, una vez:**
  - Primero se abre aparte, por si ik_llama.cpp se para con un modelo que no conoce.
  - Después se lee un texto corto con los dos motores y se compara la memoria que dejan, capa a capa.
  - Si no coincide, lee el motor propio y lo dice. El resultado se guarda en `perfiles/<modelo>.ik`.
- Si ik_llama.cpp no está (en Mac, por ejemplo), lee llama.cpp; y si tampoco puede, el propio.

## 🔀 3.9: lee ik_llama.cpp, escribe el motor propio, turnos en Rust y modelos por API key

- **ik_llama.cpp lee el prompt y el motor propio escribe la respuesta.** [ik_llama.cpp](https://github.com/ikawrakow/ik_llama.cpp)
  tiene núcleos de CPU muy rápidos para leer muchos tokens a la vez. Va en una biblioteca aparte (`cece_ik`, carpeta
  `lector-ik/`) con su propio ggml escondido, así que no choca con el llama.cpp del programa (que sigue en b12931).
  Los instaladores la compilan solos (`cmake --build build --target cece-ik`) en Windows y Linux. En Mac aún no
  compila. Si no se puede compilar, o la CPU no tiene lo que se usó al compilarla, el prompt lo lee llama.cpp como antes.
  - `--leer auto` (lo normal): ik_llama.cpp o el motor propio, el que mida más rápido en tu equipo.
    `--leer ik` lo fuerza, `--leer llama` usa llama.cpp y `--motor mixto` usa ik_llama.cpp si está.
  - Solo se copia la memoria de los tokens nuevos (no la del chat entero), y lo que escribió la IA se le pasa a
    ik_llama.cpp sin volver a leerlo.
  - Medido aquí (2 núcleos AVX-512, banco MoE Q4_K_M, 512 tokens de prompt):

    | Lee el prompt | tok/s |
    |---|---|
    | llama.cpp b12931 | 292 |
    | motor propio | 441 |
    | **ik_llama.cpp** | **851** |

    Con pesos F16 el texto sale igual lo lea quien lo lea (misma huella).
- **Turnos de la gráfica y la RAM en cada token** (en **Rust**, `nucleo/rust/turnos`):
  - Los expertos activos de cada token se calculan en la gráfica y los demás esperan en la RAM. Se van turnando
    según lo que pida cada token.
  - Si un experto no está en la VRAM, el programa decide si subirlo (echando a uno más frío) o calcularlo en la CPU a
    la vez. Elige lo que haga terminar antes a los dos, con precios fijos (bus, VRAM y CPU).
  - **El adivino entra un poco:** antes de llegar a la capa siguiente, sube a la gráfica hasta 2 de los expertos que
    da por seguros, mientras la CPU calcula la atención. Con la gráfica por software, de 95 subidos por adelantado se
    usaron 94. `CECE_ADELANTO=N` cambia cuántos (0 lo apaga).
  - El reparto se hace con enteros y siempre igual: el mismo texto en cada ejecución.
  - Si no hay Rust (cargo), va una versión en C++ que decide exactamente lo mismo (`nucleo-prueba --turnos` compara
    20 000 casos). El instalador de Windows ofrece instalar Rust con winget.
- **☁️ Modelos por API key**, con los mismos niveles de razonamiento (`--pensar bajo|medio|alto|extra|max|xmax|N`
  y `personalizado`):

  ```text
  cece-local-ai-run claves poner openai            te pide la clave sin que se vea (o la variable OPENAI_API_KEY)
  cece-local-ai-run claves                         qué claves hay · claves probar P · claves modelos P · claves quitar P
  cece-local-ai-run chat openai:gpt-5.5 --pensar medio
  cece-local-ai-run chat anthropic:claude-sonnet-5-5 --pensar extra
  cece-local-ai-run chat google:gemini-3.1-pro-preview · kimi:kimi-k3 · deepseek:deepseek-v4-pro
  ```

  | Nivel | OpenAI | Anthropic | Google | Kimi / DeepSeek |
  |---|---|---|---|---|
  | no | effort none | thinking off, effort low | thinkingLevel low (2.5: 0) | thinking off / effort low |
  | bajo (1024) | low | effort low | low (2.5: 1024 tokens) | low |
  | medio (4096) | medium | medium | medium (2.5: 4096) | high |
  | alto (12000) | high | high | high (2.5: 12000) | high |
  | extra (20000) | xhigh | xhigh | high (2.5: 20000) | high |
  | max / xmax | max | max | high (2.5: el máximo) | max |

  - Los Claude 4.5 y anteriores reciben el presupuesto en tokens (`budget_tokens`); los nuevos, thinking adaptativo.
  - Si la API enseña el razonamiento y se pasa del presupuesto del nivel, se corta y el modelo responde con lo
    pensado, como con los modelos locales.
  - Si un modelo no admite un valor (por ejemplo `max`), se baja un escalón y se avisa.
  - Las claves se guardan en `UserAndChats/claves.json`, solo legible por tu usuario. Nunca van en la línea de órdenes
    de curl (se verían en la lista de procesos). Las variables de entorno mandan sobre lo guardado. Para otra dirección
    (un proxy, por ejemplo): `--url` o `OPENAI_BASE_URL`, `ANTHROPIC_BASE_URL`, `GEMINI_BASE_URL`, `MOONSHOT_BASE_URL`
    y `DEEPSEEK_BASE_URL`.
  - Los chats, la memoria y los plugins funcionan igual que con un modelo local.

## 🎯 3.8: precisión estricta, gráfica y RAM a la vez, y modelos gigantes sin cierres

- **Precisión estricta** (`--precision estricta`, o `config precision estricta`): el texto sale igual que con
  llama.cpp, porque calcula llama.cpp. La memoria K/V va siempre en 16 bits, como en llama.cpp de serie (nunca en 8),
  y solo se usan atajos que no cambian ni un número: la especulativa da el mismo texto con y sin ella.
  - Sin esa opción, el motor propio hace las mismas cuentas enteras que llama.cpp. Con pesos F16/F32 da los mismos
    200 tokens que llama.cpp en todas las arquitecturas probadas. Con pesos comprimidos suma los decimales en otro
    orden (diferencias de 1e-7), y en un empate puede elegir otro token, igual que llama.cpp consigo mismo al cambiar
    flash attention o la K/V.
- **La gráfica y la RAM calculan a la vez, sin esperar turno:**
  - Los expertos que llegan a la VRAM se suben desde el hilo de la gráfica, en el mismo envío que el cálculo.
    Mientras tanto, la CPU calcula los suyos (antes la CPU esperaba a que acabara la subida).
  - Hay un hilo fijo para la gráfica (antes se creaba uno por capa y token).
  - Cada FFN (experto, compartido o capa densa) va en un solo envío: gate·up, activación (shader nuevo) y down.
  - q, k y v (y las proyecciones de DeltaNet y MLA) también van juntas: la mitad de envíos por token (111 → 56 en el
    banco MoE).
  - Mientras se suben a la gráfica los pesos densos, la RAM ya va trayendo los expertos más usados.
- **Mismo texto en cada ejecución con gráfica:** qué expertos calcula la gráfica se decide de una vez por capa, en
  orden, sin depender de cuál llegó antes a la RAM ni del perfil de otras veces.
- **Modelos gigantes (DeepSeek, Kimi, Qwen) más grandes que la RAM:**
  - Antes, la caché de expertos podía comerse casi toda la RAM y el sistema cerraba el programa.
  - Ahora deja sitio para los pesos densos, la memoria del contexto y un margen. Se avisa si pediste más de lo que cabe.
  - Si el modelo lo ejecuta el motor propio, ya no se mide con llama.cpp: arranca antes y no se cierra con modelos que
    esta versión de llama.cpp no sabe preparar.
  - Medido aquí con un «mini-Kimi» (deepseek2 con MLA, 80 expertos, 8,8 GB en 7,7 GB de RAM libre, solo CPU):

    | | Escribir | Leer |
    |---|---|---|
    | antes | se cerraba (sin memoria) | — |
    | llama.cpp b12931 | 7,0 tok/s | 26 tok/s |
    | cece 3.8 | 7,3 tok/s | 31 tok/s |

  Con modelos que no caben en la RAM, la velocidad la marca el SSD.
- **Arreglado un cierre que pasaba de vez en cuando con muchos núcleos** (de los que se ven en un Ryzen de 16 hilos
  o en un Mac). Si un hilo de la CPU se quedaba parado justo entre dos repartos, podía contar como hecho un trabajo
  ajeno, y el programa seguía antes de que los demás acabaran. Con 2 hilos no pasa nunca. Ahora cada hilo lee de una
  vez qué reparto es y cuántos trabajan en él. Forzando ese momento, antes fallaban 65 de cada 3000 repartos y ahora
  ninguno.

## ⚡ 3.7: escritura especulativa siempre activada, también en modelos híbridos

- **Va sola, sin pedir nada**, con los dos motores. Antes el motor propio la apagaba en los modelos con capas
  recurrentes (Qwen3.5, Qwen3.6, Qwen3-Next: DeltaNet + atención). Ahora también se usa con ellos.
- **Mismo texto, token a token.** Si un token propuesto falla, el estado de las capas recurrentes vuelve atrás:
  se recupera el de antes de comprobar y se rehacen solo los tokens aceptados, con las mismas cuentas. Al acabar cada
  respuesta se deshace lo que quedó sin confirmar. `charla-prueba modelo.gguf --especulativa-igual` lo comprueba,
  también proponiendo en cada token para forzar muchos rechazos.
- **Medido aquí** (híbrido de prueba qwen35moe, 2 núcleos, misma huella con y sin):

  | | Escribir |
  |---|---|
  | sin especulativa | ~155 tok/s |
  | con especulativa (por defecto) | ~285 tok/s |

  Cuánto sube depende de cuánto se repita el texto; si no compensa, propone menos o nada.
- Se sigue pudiendo apagar con `--sin-especulativa` o `--especulativa no`.

## 💭 3.6: niveles de razonamiento y personalizado

- Niveles: `bajo` = 1.024 tokens, `medio` = 4.096, `alto` = 12.000 (por defecto), `extra` = 20.000, `max` = 56.000,
  `xmax` (sin límite y repasa) y `no`.
- `personalizado`: eliges los tokens de entrada (leer) y de salida (escribir), con `--entrada N --salida N` o
  `/pensar personalizado ENTRADA SALIDA`.
- Cada nivel abre el chat con contexto suficiente para su razonamiento, si el modelo y la memoria dan. Si no, lo dice y
  piensa hasta donde quepa.
- Con un modelo que razona, se deja sitio para el razonamiento entero: los mensajes viejos se olvidan antes.
- El motor propio ya no puede pedir más memoria de la que hay para el contexto: su caché va como mucho al 40 % de la
  RAM libre, como con llama.cpp.

## 🧠 3.5: adivino más certero, piensa sin cortes y misma calidad

**Adivino de expertos.** La adivinanza afinada usa la media de la atención de los últimos tokens, no solo la del
anterior. Lleva un margen por capa y ensancha el margen cuando el token se sale de lo normal.

| Texto | Antes: adivina / acierta | Ahora: adivina / acierta |
| --- | --- | --- |
| Prompt corto | 99,90 % / 83,6 % | 99,87 % / 94,4 % |
| Prompt del banco | 99,88 % / 87,0 % | 99,89 % / 92,1 % |
| Un token repetido | 99,95 % / 96,4 % | 99,94 % / 96,6 % |

- Con la cocina a medias, el 100,0 % de los expertos que hacían falta ya estaban en la RAM.
- Con el prompt corto, al traer menos expertos de sobra, escribió a 62 tok/s en vez de 28.
- **100 % adivinado con un 99,5 % de acierto no se puede.** El enrutador de una capa depende de la atención de esa
  misma capa, que aún no está calculada. Con lo que se sabe antes, ni eligiendo el mejor margen para cada token se
  pasa del 89-97 % de acierto.
- **La adivinanza nunca cambia el resultado.** Solo adelanta la carga de expertos; los que se usan los elige siempre el
  enrutador de verdad. Si faltó alguno, se espera a que llegue.

**Piensa todo lo que haga falta.** El razonamiento ya no se corta antes de su nivel. Solo se cierra si el contexto
se va a acabar, para que quepa la respuesta, y entonces lo avisa: «razonamiento cerrado tras N tokens: se acababa el
contexto». (Desde la 3.6 cada nivel tiene sus tokens: mira «Niveles de razonamiento» más abajo.)

**Misma calidad con la aceleración** (lo comprueban las pruebas):

- La escritura especulativa da exactamente el mismo texto que sin ella, también al azar (temperatura 0,8, misma
  semilla). Lo comprueba `charla-prueba modelo.gguf --especulativa-igual`.
- Un token da el mismo resultado bit a bit solo o en una tanda.
- Los núcleos AVX-512 dan las mismas sumas que ggml.
- Ningún token se salta: cada token escrito sale del modelo con sus logits.

**Velocidad.**

- Al leer el prompt, cada token se cuantiza una vez (antes, una vez por experto).
- La entrada se ordena para el núcleo una sola vez (antes, en cada llamada).
- La atención va de 8 en 8 tokens.
- En el motor, leer 512 tokens pasó de 1356 a ~1200-1250 ms (de 378 a 410-430 tok/s).
- En el programa entero la diferencia con la 3.4 queda dentro de lo que varía la máquina (±8 %). Lee 390-430 tok/s.
- Escribir no cambia: 56-59 tok/s sin especulativa, 68-70 con ella en respuestas de 128 tokens y ~100 en respuestas de
  512 (el texto del banco se repite y la especulativa acierta mucho).
- **450 leyendo y 150 escribiendo no se alcanzan en esta máquina.** Escribir está limitado por la memoria (~257 MB por
  token a 22 GB/s, techo de unos 85 tok/s sin especulativa). Leer lo limitan los núcleos y los 2 núcleos de CPU.

## ⚡ 3.4: núcleos AVX-512 propios y escritura especulativa que aprende

- **Núcleos propios para Q4_K, Q6_K, Q8_0 y Q5_0** (los formatos de un Q4_K_M), con AVX-512. Cada fila de pesos se
  desempaqueta una vez y sirve para 1-8 tokens a la vez. Dan las mismas sumas que ggml: la diferencia relativa es menor
  de 1e-6. Lo compruebas con `nucleo-prueba modelo.gguf --comparar-nucleos`, y las pruebas lo hacen solas.
  - Comprobar 4 tokens de la escritura especulativa cuesta un 24 % menos.
  - Leer el prompt va un 8-10 % más rápido.
  - Sin AVX-512 se usan los de ggml, como antes.
- **La escritura especulativa aprende cuánto acierta.**
  - Cada token propuesto lleva su seguridad: cuántas veces vino después de lo mismo.
  - El motor aprende cuánto acierta cada nivel de seguridad y cuánto cuesta comprobar 1 + L tokens. Con eso propone los
    que más tokens dan por segundo.
  - Si el texto no se repite, deja de proponer solo. Lo aprendido se guarda entre respuestas.
- **RoPE una vez por token**, y no una vez por cabeza.
- **Mejor reparto entre hilos** en la atención y en los expertos al leer el prompt.

**Velocidad, en la misma tanda** (banco MoE, prompt 512, escribe 128; mediana y mejor de 6):

| | Leer prompt | Escribir |
| --- | --- | --- |
| llama.cpp b12931 | 271 tok/s (mejor 286) | 26 tok/s (mejor 31) |
| cece 3.4, sin especulativa | 317 tok/s (mejor 394) | 52 tok/s (mejor 59) |
| **cece 3.4** | **331 tok/s (mejor 379)** | **67 tok/s (mejor 73)** |

En esta tanda la máquina iba lenta: el mismo llama.cpp dio 287 en la tanda de la 3.3. Por eso 3.3 y 3.4 se midieron
también por parejas, una justo detrás de la otra y leyendo con el motor propio (`--leer cece`):

- Respuestas de 512 tokens: la 3.4 lee un 8 % más rápido y escribe un 7 % más rápido.
- Respuestas de 128 tokens: quedan iguales (±3 %, lo que varía la máquina). La especulativa necesita algo de texto
  para aprender.
- Solo el motor, sin el resto del programa: leer va un 8-10 % más rápido y escribir un 6 % más rápido.

En los ratos en que la máquina va rápida, la 3.4 lee 380-415 tok/s y escribe 73-85 tok/s.

**120 tok/s escribiendo no se alcanza en esta máquina.** Cada token lee unos 257 MB:

- 128 MB de la capa de salida (vocabulario de 152 000 palabras);
- unos 100 MB de expertos;
- 24 MB de atención.

Con 22 GB/s de memoria, el techo es de unos 85 tok/s, y el motor llega al 70-80 % de ese techo. La escritura
especulativa lo sube un 30-60 %, pero el texto del banco solo es previsible en un 75 % de los tokens.

## 🔮 3.3: adivino casi exacto

El adivino trae de antemano los expertos que va a usar cada capa (sirve cuando no caben todos en la RAM: `--ram-expertos`).
Ahora casi nunca falla y apenas trae de más:

| Banco (MoE de 64 expertos, 8 por token), 400 tokens | Adivina de lo elegido | De lo que adivina, acierta | Expertos por capa |
| --- | --- | --- | --- |
| 3.2 (`--adivino-extra 4`, el valor de entonces) | 98,4 % | ~65 % | 12 |
| **3.3, token a token** | **99,95 %** | **95 %** | 8,3 |
| 3.3, con la escritura especulativa (lo que ve la cocina) | 99,9 % | 87 % | — |

- **Margen por dudas en vez de expertos fijos de más.** La afinada pide los 8 del enrutador y además solo los dudosos:
  los que quedan a menos de `margen` errores típicos del octavo. El error típico se mide en cada capa, comparando lo
  adivinado con lo que elige de verdad. El margen se ajusta solo: sube con cada fallo y baja poco a poco, hasta fallar
  1 de cada 2000.
- **La temprana solo pide lo seguro** (a más de medio error típico por encima del octavo). Da más tiempo para traerlo y
  acierta el 97 %. Lo que falte lo pide la afinada.
- **Errores arreglados:** las «pistas» aprendidas (token anterior, uso reciente) estropeaban la afinada: bajaba del 99 %
  al 92 %. Ya no se usan. La adivinanza de dos capas por delante (L+2) acertaba solo el 63-75 % y llenaba la cocina de
  expertos que no servían; ya no se hace. Tras comprobar borradores, el adivino usaba la atención del último borrador,
  aunque se hubiera rechazado; ahora usa la del último token aceptado. Y el primer token tras leer el prompt ya tiene
  esa atención.
- `--adivino-extra` sigue existiendo (expertos fijos de más), pero ahora vale 0 por defecto.

**Velocidad, en la misma tanda** (mediana y mejor de 6):

| | Leer prompt | Escribir |
| --- | --- | --- |
| llama.cpp b12931 | 287 tok/s (mejor 292) | 29 tok/s (mejor 35) |
| cece 3.3, sin especulativa | 341 tok/s (mejor 361) | 55 tok/s (mejor 63) |
| **cece 3.3** | **340 tok/s (mejor 361)** | **64 tok/s (mejor 73)** |

145 tok/s escribiendo no es posible en esta máquina: con 2 núcleos y 20-25 GB/s de memoria, el techo de este modelo
es de 73-91 tok/s (ver 3.2). Con la cocina a 400 MB (la mitad de los expertos en RAM) escribe igual de rápido que con
todo en RAM.

## 🗜️ 3.2: comprimir modelos y leer más rápido

**Comprimir un modelo** (cuantizarlo) sin salir del programa, con el cuantizador de llama.cpp:

```
cece-local-ai-run comprimir qwen4-35b-a3b                     # BF16 → Q4_K_M (lo recomendado)
cece-local-ai-run comprimir qwen4-35b-a3b Q6_K --borrar-original
```

- De un modelo del catálogo coge la copia más precisa que haya en `Modelos/<id>/` (por ejemplo la BF16 descargada),
  mira que quepa en el disco, escribe en `Modelos/<id>/<CUANT>/` y lo deja instalado: `chat <id>` ya usa el comprimido.
- El original se queda (bórralo con `--borrar-original`). También vale un `.gguf` cualquiera: `comprimir archivo.gguf Q5_K_M`.
- Tipos: Q8_0, Q6_K, Q5_K_M, Q5_K_S, Q4_K_M, Q4_K_S, IQ4_XS, IQ4_NL, MXFP4_MOE, Q4_0, Q3_K_L, Q3_K_M, Q3_K_S, Q2_K.
  IQ1/IQ2 necesitan una matriz de importancia: esos, mejor descargarlos ya hechos con `instalar`.
- Un modelo que dejes en la carpeta de su id (`Modelos/qwen4-35b-a3b/BF16/…`, también partido en trozos) cuenta ya como
  instalado: sale con ✓ en `modelos` y se usa por su id.

| Banco (2 núcleos, MoE de 1 GB Q4_K_M, prompt 512, 128 tokens; mediana y mejor de 6, misma tanda) | Leer prompt | Escribir |
| --- | --- | --- |
| llama.cpp b12931 | 257 tok/s (mejor 308) | 27 tok/s (mejor 31) |
| cece 3.2, sin especulativa | 310 tok/s (mejor 356) | 50 tok/s (mejor 58) |
| **cece 3.2** | **320 tok/s (mejor 363)** | **57 tok/s (mejor 65)** |
| cece 3.2, `--leer auto` (lo normal) | 314 tok/s (mejor 341) | 61 tok/s (mejor 71) |

Con el motor propio solo y alternando 3.1 y 3.2 en la misma tanda (8 veces cada uno): leer 312 → 333 tok/s (+7 %).
Escribir queda igual (48 → 53, dentro del ruido).

**¿Y 90 tok/s escribiendo?** En esta máquina no se puede. Cada token lee ~274 MB: salida 128 MB, expertos 105 MB,
atención y K/V 41 MB. La memoria da 20-25 GB/s con 2 núcleos, así que el techo es de 73-91 tok/s aunque todo fuera
perfecto, y el motor ya va a ~85 % de ese techo. La especulativa solo suma cuando el texto se repite: en este banco,
1,1-1,3 veces. En un equipo con más ancho de banda de memoria (DDR5 de dos canales, más núcleos), el techo sube en
proporción.

Qué cambió en el motor:

- **Atención con AVX-512:** las puntuaciones salen de 16 filas de K a la vez, sumadas en árbol al final, y la salida
  lleva 64 valores por consulta en registros. El núcleo de la atención al leer el prompt baja un 21 %. El error frente a
  un cálculo en double es de 2·10⁻⁷, el mismo que con AVX2. Los logits ya no salen bit a bit iguales que con AVX2 (las
  sumas van en otro orden), pero con y sin especulativa el texto sigue siendo idéntico.
- **Comprobar pocos tokens fila a fila:** con menos de 16 tokens (los 2-9 que comprueba la especulativa, o un experto
  con pocos tokens) ya no se reordenan los pesos para el núcleo de bloques. Comprobar 4-6 tokens cuesta ~15-20 % menos.
- **SiLU vectorial** (8 a la vez, la de ggml) en los expertos y en la FFN densa.

Errores arreglados:

- Un búfer `thread_local` de la multiplicación con pesos F16/BF16 se usaba sin construir en los hilos de trabajo y no
  se liberaba nunca. Era comportamiento indefinido; lo encontró AddressSanitizer.
- Los modelos puestos en `Modelos/<id>/` no se encontraban por su id.
- La lista de modelos sueltos enseñaba solo el tamaño de la primera parte de un modelo partido, y con el nombre
  «…-00001-of-00003». Ahora sale el tamaño total y el nombre sin el sufijo, que también vale para usarlo.
- `--leer auto` guardaba sus medidas con la firma de la 3.1. Ahora vuelve a medir con la versión nueva.

Comprobado: los cuatro modelos de prueba dan lo mismo que llama.cpp (diferencia ≤ 1,2·10⁻⁷, IGUAL), con lote y token a
token. AddressSanitizer, UBSan y ThreadSanitizer salen limpios (con cocina de expertos, adivino y especulativa), y
`pruebas/probar.py` pasa entero.

## ⚡ 3.1: más rápido leyendo y escribiendo (mezcla de los dos)

`--leer auto` (lo normal) mezcla los dos: lee el prompt con el motor que vaya más rápido en tu equipo y escribe
siempre con el propio. Mide cada uno dos veces (la primera lee con la caché fría y no cuenta sola), lo apunta en
`perfiles/<modelo>.lectura` y la próxima vez empieza ya con el bueno. Si el propio le saca más de un 15 % a llama.cpp,
ni siquiera abre llama.cpp (ahorra RAM y tiempo de carga). Con otra versión, otro equipo u otro contexto, vuelve a medir.

| Banco (2 núcleos, MoE de 1 GB Q4_K_M, prompt 512, 128 tokens; mediana y mejor de 6) | Leer prompt | Escribir |
| --- | --- | --- |
| llama.cpp b12931 | 277 tok/s (mejor 292) | 32 tok/s (mejor 33) |
| cece 3.0 | 269 tok/s | 45 tok/s |
| **cece 3.1** | **321 tok/s (mejor 346)** | **53 tok/s (mejor 66)** |

Esta máquina de pruebas es una virtual con mucho ruido: el mismo banco va de 50 a 66 tok/s escribiendo según el
momento (en un rato tranquilo, la mediana sin especulativa fue de 66). La comparación justa es la de la misma tanda:
el propio escribe ~1,7 veces más rápido que llama.cpp y lee ~15 % más rápido.

Qué cambió (todo comprobado con el mismo programa, alternando con y sin el cambio):

- **AVX-512** (Intel desde Cascade Lake, AMD Zen 4): copia de los núcleos de ggml compilada con AVX-512 + VNNI, elegida
  al arrancar. Leer el prompt: 261-270 → 330-342 tok/s. Los logits salen idénticos a los de AVX2.
  `CECE_SIN_AVX512=1` la apaga.
- **Pedir la memoria por adelantado** (prefetch) en cada fila de pesos: con filas cortas (los expertos de un MoE) el
  procesador esperaba a la memoria en cada fila. Escribir: 37-46 → 57-65 tok/s; el MoE pasa de ~400 a ~210 µs por capa.
- **Atención de un token por grupos GQA**, con prefetch de K y V: cada fila de K/V se lee una vez por grupo. Con 2048
  tokens de contexto, la atención pasa de 1,4 ms a 0,4 ms por capa (escribir: 27 → 38-43 tok/s).
- **q, k y v en un solo reparto** entre hilos al escribir.
- **Especulativa que mira lo que cuesta:** mide cuánto cuesta comprobar cada token de más (en un MoE, cada uno trae sus
  expertos) y propone los que más tokens den por tiempo, o ninguno si no compensa. El borrador elige lo que vino después
  *más veces* (no solo la última), y ya no mueve memoria al aceptar.

El texto no cambia por ninguno de estos atajos: con o sin AVX-512 y con o sin especulativa sale lo mismo (misma huella
en el banco). Frente a la 3.0 puede cambiar algún decimal, porque la atención de un token ahora suma igual que la del
prompt (y por eso la especulativa acierta más).

## 🔀 3.0: motor mixto, adivino al 95 %, ajustes desde PowerShell y actualizar todo

**Motor mixto: llama.cpp lee, el motor propio escribe.** llama.cpp b12931 lee el prompt (sus núcleos para muchos
tokens a la vez están muy afinados) y su memoria K/V se copia en la del motor propio, que calcula el último token y
escribe la respuesta con su cocina de expertos, el adivino y la especulativa. Los dos mapean el mismo archivo, así que
el modelo no ocupa el doble. Si llama.cpp ya tiene leída parte de la conversación no la relee; si le falta un trozo
grande que el propio sí tiene (la respuesta, un chat recuperado del disco), se lo pasa el propio.

```text
--leer auto    (lo normal) mide los dos y lee el más rápido; cada 12 lecturas vuelve a probar el otro
--leer llama   siempre llama.cpp  (= --motor mixto)
--leer cece    siempre el propio
```

Solo con atención normal (qwen2, qwen3, qwen3moe, llama, mistral3) y si el modelo cabe en la RAM libre; con MLA,
capas recurrentes o un formato que no cuadra lee el propio, sin fallar. **Comprobado:** con pesos F16 el texto sale
idéntico lea quien lea (misma huella, también en las pruebas automáticas de Windows, macOS y Linux). Con pesos
cuantizados cambia algún decimal (llama.cpp guarda la K/V en F16) y el texto puede separarse a la larga, como entre
dos programas distintos.

**Adivino: 95 % de los expertos con `--adivino-extra 4` (el valor por defecto hasta la 3.2).** Tres cambios:

1. **Afinado:** al terminar cada capa, la siguiente se adivina otra vez con el residuo completo (lo que de verdad le
   llega salvo su atención). Lo que falte se trae mientras se calcula esa atención.
2. **La atención del token anterior:** a ese residuo se le suma lo que la atención de esa capa sumó en el token
   anterior (cambia poco de un token al siguiente). También en la adivinanza temprana.
3. **Pistas aprendidas:** los expertos del token anterior y los más usados últimamente suman a la puntuación del
   enrutador con un peso que el motor aprende solo, token a token (perceptrón por parejas). Si no ayudan, su peso baja a 0.

| MoE de 1 GB (64 expertos, 8 por token), cocina de 400 MB | `--adivino-extra 2` | `--adivino-extra 4` | `--adivino-extra 6` |
| --- | --- | --- | --- |
| 2.9: adivina el … % de lo elegido | 76,5 % | 81,2 % | — |
| **3.0** | **93,4 %** | **95,5 %** | **97,1 %** |
| 3.0, de lo que adivina acierta | 55,8 % | 51,3 % | 47,2 % |

«Acierta X % de lo que adivina» nunca puede pasar de k/(k+extra) (8/12 = 67 % con extra 4): adivinar de más es el
precio de no esperar. Medido en un modelo de prueba con pesos aleatorios; en uno de verdad el número cambia (el bench
y `--verbose` lo enseñan: «adivino por token: temprano … afinado … juntos …»).

**Más rápido y siempre igual:**

- **La misma salida en cada ejecución.** Antes la suma de los expertos de un token dependía de cuál llegaba antes del
  SSD, y el texto podía cambiar de una vez a otra. Ahora cada experto deja su salida en su hueco y se suman en orden fijo.
- **Especulativa que se adapta:** propone tantos tokens como suele acertar (en un MoE, comprobar tokens que no valen
  trae expertos de más). En el banco: 31/70 aceptados y 45 tok/s (antes 13/67 y ~34).
- **Sin cocina si los expertos caben holgados en la RAM:** los lee directamente del archivo (leer el prompt: 186 → 225
  tok/s en el banco).

| Banco (2 núcleos, MoE de 1 GB Q4_K_M, prompt 512, 128 tokens) | Leer prompt | Escribir |
| --- | --- | --- |
| llama.cpp b12931 | 287 tok/s | 34 tok/s (29 con su especulativa la 1.ª vez) |
| **cece 3.0** | 269 tok/s | **45 tok/s** (37 sin especulativa) |
| **cece 3.0, mixto** (`--leer llama`) | **277 tok/s** | 38 tok/s |

En esta máquina (2 núcleos) llama.cpp lee solo un 7 % más rápido; con muchos núcleos y AVX-512 la diferencia crece y
`--leer auto` se pasa solo a llama.cpp. **No medido contra el motor externo** (no se puede ejecutar aquí). El adivino
de terceros (RouterLookahead v2) es el que traía la 2.9; el de la 3.0 le suma el afinado, la atención anterior y las pistas
aprendidas: en el mismo banco pasa del 81 % al 95,5 % con `--adivino-extra 4`.

**Ajustes desde PowerShell (o cualquier terminal):** `cece-local-ai-run config` (o el alias corto `cece config`).

```powershell
cece config                        # ver todos los ajustes y sus valores
cece config contexto 16384         # desde ahora, todas las órdenes usan 16384
cece config motor mixto            # llama.cpp lee y el propio escribe
cece config adivino-extra 6
cece config pensar alto
cece config plugins no
cece config modelo qwen3.6-35b-a3b # el modelo por defecto (igual que «usar»)
cece config quitar contexto        # vuelve a lo normal
cece config reiniciar              # todo como de fábrica
cece-local-ai-run completar powershell | Out-String | Invoke-Expression   # Tab completa órdenes, ajustes y valores
```

Se guarda en `UserAndChats\config.json`. Lo que escribas en cada orden manda sobre lo guardado (`--contexto 4096`, o
`--adivino si` para los ajustes de sí/no). Claves: motor, leer, precision, contexto, pensar, entrada, salida, temp, max, hilos, sistema, adivino,
adivino-extra, expertos-gpu, expertos-ram, ram-expertos, vram, gpu, cpu, backend, kv, especulativa, borrador, lote,
carga, plugins, memoria, perfil, revisar, color, equipo. En bash/zsh: `source <(cece-local-ai-run completar bash)`.

**Actualizar todo:** volver a lanzar el instalador (o `cece-local-ai-run actualizar programa`) trae el código nuevo,
pone al día las herramientas y recompila:

| Sistema | Qué pone al día |
| --- | --- |
| Windows | Git, CMake, Vulkan SDK y Visual Studio Build Tools con `winget upgrade` (si los reconoce winget; si no hay versión nueva, lo dice y sigue); Git y CMake portátiles cuando el instalador trae una versión nueva |
| Linux | git, curl, CMake, el compilador y Vulkan con apt, dnf, zypper o apk (solo los que ya estén; en Arch, dice que uses `pacman -Syu`) |
| macOS | git y CMake con Homebrew, si los instaló Homebrew |
| Todos | el código (`git pull` si es una copia sin cambios tuyos; si el instalador cambió, sigue con el nuevo) |

llama.cpp se queda en b12931 a propósito: el motor mixto lee el formato de su memoria. En Windows, `actualizar
programa` abre otra ventana y cierra el programa para poder reemplazarlo. `CECE_SIN_ACTUALIZAR=1` lo desactiva (en CI
tampoco se actualiza).

## 🧠 Motor propio (2.0, ampliado en 2.1)

`--motor auto` (lo normal) usa el motor propio si sabe ejecutar el modelo y llama.cpp si no; y si el propio no puede
cargarlo (un tokenizador o una variante que aún no sabe), pasa solo a llama.cpp: **cualquier GGUF funciona**.
`--motor cece` o `--motor llama` lo fuerzan.

**Modelos que sabe ejecutar:** Qwen2 / 2.5 / 3 (normales), Qwen3 MoE, Qwen3.5 / 3.6 / 3.8 (híbridos: atención con
puerta + Gated DeltaNet, MoE con experto compartido), **Qwen3-Next**, DeepSeek V2 / V3 / V3.1 / R1 y Kimi K2.x (MLA +
MoE con sesgo de selección y grupos de expertos), **Llama 1/2/3.x, Mistral y Mixtral** (y casi todos sus derivados, que
usan la arquitectura `llama`) y **Mistral 3** (Mistral Small/Large 3, Ministral 3, con temperatura de atención).
Formatos de peso: F32, F16, BF16, Q4_0, Q4_1, Q5_0, Q5_1, Q8_0, Q2_K…Q6_K, IQ1…IQ4, TQ1/TQ2 y MXFP4 en la CPU; en la
gráfica **F32, F16, BF16, Q4_0, Q4_1, Q5_0, Q5_1, Q8_0, Q2_K, Q3_K, Q4_K, Q5_K, Q6_K, IQ4_NL, IQ4_XS y MXFP4** (los
IQ1/IQ2/IQ3 van a la CPU).

**Cómo trabaja la cocina** (con la idea de adivinar):

| Rol | Pieza | Qué hace |
| --- | --- | --- |
| 🥫 Despensa | SSD | Cada experto se lee **suelto** del GGUF (sus filas de gate/up/down están seguidas) |
| 🧑‍🍳 Ayudante | RAM | Caché de expertos con un tamaño fijo (`--ram-expertos GB`); saca el que lleva más tiempo sin usarse |
| 🏃 Pasaplatos | CPU | Hilos que traen del SSD a la RAM: primero los que hacen falta ya, luego los adivinados. El procesador copia los de la RAM a la gráfica |
| 👨‍🍳 Cocinero | GPU | Pesos densos en la VRAM y huecos para expertos; calcula con Vulkan (NVIDIA, AMD, Intel) |
| 🔮 Adivino | — | **RouterLookahead v2**: con el residuo tras la atención más el experto compartido, normalizado con la ganancia de la capa objetivo, prueba el enrutador de las capas **L+1 y L+2** y pide esos expertos por adelantado (L+2 solo los que tienen confianza) |

Código de terceros con licencia MIT (en `nucleo/src/cocina/adivino/`; créditos en `nucleo/AVISOS.md`) y sus ideas:

- **RouterLookahead v2** (`router_lookahead_v2.hpp`): el adivino de arriba, en **su propio hilo** con un buzón
  (`LatestLookaheadMailbox`: nunca bloquea y siempre trabaja con lo más nuevo). En el MoE de 1 GB adivina el
  76 % de los expertos elegidos sin margen (antes 71 %) y el 86 % con `--adivino-extra 4` (antes 84,5 %).
- **Devolver la caché de archivos** (`page_cache_drop.hpp`): si los expertos no caben en la RAM, cada experto leído se
  devuelve de la caché del sistema (ya está en la del ayudante), para no tenerlo dos veces.
- **Reparto en tres**: los expertos que están en la VRAM los calcula la GPU; los demás, la CPU **a la vez** (en otro
  hilo). Solo se suben a la VRAM unos pocos por token, y solo si están más "calientes" que el que sale (con poca VRAM,
  2-8 por token, según las reglas de poca VRAM). `CECE_SUBIDAS_POR_TOKEN` lo cambia.
- **Perfil de expertos** (#477): cuenta cuánto se usa cada experto, lo guarda al salir y, la próxima
  vez que abres el modelo, los más usados empiezan a subir a la RAM desde el principio. `--sin-perfil` lo apaga.

La cocina solo se pone en marcha cuando hace falta: si hay gráfica (los huecos de la VRAM se llenan desde la RAM) o
si los expertos no caben holgados en la RAM. Si caben, se leen directamente del archivo, que es más rápido.
`--ram-expertos GB` la activa siempre.

**Reparto de expertos entre RAM y gráfica** (modelos MoE, motor propio): todos los expertos se llevan a la RAM y a la
VRAM, por partes iguales por defecto. `--expertos-gpu N` pone N expertos por capa en la gráfica y el resto en la RAM;
`--expertos-ram N` hace lo contrario. También valen `--ram-expertos GB` / `--vram GB` si prefieres indicar gigas. Ejemplo: `cece-local-ai-run chat gpt-oss-120b --expertos-gpu 40`.

`/cocina` en el chat enseña cuántos expertos ya estaban en la RAM y en la VRAM, cuántos calculó la CPU a la vez, cuánto
se leyó del SSD y cuánto acierta el adivino.

**Varias gráficas.** Por defecto usa todas las dedicadas a la vez (si no hay ninguna, la integrada): las capas se
reparten según la VRAM libre de cada una, y los expertos van a la que más tiene. `--gpu 0,1` elige cuáles,
`--gpu todas` incluye también las integradas y `--cpu` no usa ninguna.

**Gráficas y controladores.** Al arrancar mira qué gráficas tiene el equipo y si Vulkan las ve con un controlador
reciente. Si falta algo te dice qué controlador se recomienda para IA y **pregunta antes** de instalarlo (por defecto
no): Intel con `winget` (Intel Driver & Support Assistant); NVIDIA y AMD en Windows abren su página oficial (la NVIDIA
App y AMD Adrenalin no están en winget); en Linux, `ubuntu-drivers` para NVIDIA y Mesa (RADV/ANV) para AMD e Intel.
`cece-local-ai-run graficas` lo revisa cuando quieras; `--sin-revisar` lo salta.

**Comprobado contra llama.cpp** con el mismo GGUF:

- logits de las 10 arquitecturas (qwen2, qwen3, qwen3moe, qwen35, qwen35moe, qwen3next, deepseek2, llama, llama
  MoE/Mixtral y mistral3) con modelos aleatorios de llama.cpp: diferencia máxima ~1e-7, por lotes y token a token, en
  la CPU y en la gráfica;
- los 16 formatos de la gráfica, tensor por tensor contra la CPU: ~1e-6;
- el reparto en tres con poca VRAM (2 huecos para 4 expertos): los mismos tokens que solo con la CPU;
- Q4_0, Q4_K_M, Q5_K_M, Q6_K, Q8_0 e IQ4_XS: ~1e-7 (usa los mismos kernels de ggml, copiados);
- tokenizador BPE y **SentencePiece** (Llama 1/2, Mistral 7B, Mixtral): idéntico en los 188 casos de prueba de
  llama.cpp (Qwen2, Qwen3.5, Llama-BPE y Llama-SPM), también al volver a texto;
- plantilla de chat (el Jinja del propio modelo; si no admite el rol "system", se junta con el primer mensaje como
  hace llama.cpp) y 32 tokens generados: idénticos, también con un Mixtral de prueba con vocabulario SentencePiece y
  plantilla `[INST]`;
- velocidad en un MoE de 1 GB con 2 núcleos: genera a 36 tok/s (llama.cpp: 30,6-37); lee el prompt a ~195-226 tok/s
  desde la 2.2 (llama.cpp: 210-231; ver abajo). Con la cocina forzada a 300 MB para 768 MB de expertos, 28,8 tok/s.

**Aún no:** DeepSeek V3.2 / V4 / V4.1, Kimi Linear / K3 / K3.1, Qwen4-exp, Gemma y Phi (van por llama.cpp) y
la cabeza MTP con el motor propio (los n-gramas sí, desde la 2.4).

## 🪨 Leer el prompt rápido (2.2)

Pensado para un PC de unos 700 € (por ejemplo una RTX 5060 de 8 GB, 16 GB de DDR5 y un Ryzen 7) con un modelo MoE
grande: los expertos que no caben en la VRAM viven en la RAM (y si tampoco caben, en el SSD), como en los motores de lectura rápida. La 2.2 se centra en la **lectura del prompt** (lo que tarda antes de
empezar a contestar):

| Qué | De dónde | Qué cambia |
| --- | --- | --- |
| Núcleos de 8 filas x 4 tokens (Q4_K, Q4_0, IQ4_NL, MXFP4) | "repack" de ggml, copiado | Cada trozo de pesos se descomprime una vez para 4 tokens. Las filas se reordenan al vuelo, así **no hace falta otra copia del modelo en la RAM** (ggml la hace) |
| tinyBLAS (Q8_0, Q5_0, Q4_0, IQ4_NL, F16, F32) | llamafile, copiado | Bloques de filas x tokens en registros, para los formatos que no tienen núcleo de 8x4 |
| Atención por grupos | propio | Las cabezas que comparten K/V (GQA) y 4 tokens leen cada fila de la caché una sola vez; exp y softmax con AVX2 (de ggml) |
| Matmul por bloques en la gráfica (`matmul.comp`) | propio | Con 16 tokens o más, cada grupo descomprime 32 filas una vez y las usa con 32 tokens (antes, otra vez cada 8 tokens). Los 16 formatos |
| Reparto CPU/gráfica de los expertos | `prefill::cpu_take`, de terceros | Al leer el prompt, de los expertos que están en la RAM y no en la VRAM, la CPU se queda los de menos tokens (hasta 8) mientras la gráfica sube y calcula el resto; cuántos, sale de que terminen a la vez (velocidad del bus medida al arrancar, precios del reparto). Solo con gráfica dedicada; `CECE_REPARTO_PROMPT=1/0` lo fuerza |
| Trozos del prompt | `prefill::chunk_plan`, de terceros | Trozos iguales en la rejilla de 256 tokens. Si los expertos vienen del SSD, trozos de hasta 2048 (cada trozo vuelve a traer casi todos los expertos, así se traen menos veces). `--lote N` lo fija |
| Cuantizar la entrada (Q8_K) con AVX2 | propio | Los mismos bytes que la versión de referencia de ggml, más rápido (también al escribir) |

Las partes con AVX2 se compilan aparte y se eligen al arrancar: el programa sigue funcionando en cualquier x86-64 (y
en ARM con los kernels genéricos).

**Medido** (MoE de 1 GB, Q4_K_M, 2 núcleos, solo CPU; `bench --prompt 512`):

| | Lee el prompt | Escribe |
| --- | --- | --- |
| motor propio 2.1 | ~126 tok/s (88-97 con 512 tokens en `nucleo-prueba`) | 35 tok/s |
| **motor propio 2.2** | **~195-226 tok/s** | **36 tok/s** |
| llama.cpp b12931 | 210-231 tok/s | 29-31 tok/s |

Los resultados siguen siendo los de llama.cpp: logits de las 10 arquitecturas a ~1e-7 en lote y token a token, en la
CPU y en la gráfica. La única diferencia: en un modelo denso Q4_K_M de prueba, un token sale a 1,5e-3 porque el núcleo
de 8x4 suma en otro orden y un valor cae justo en el límite de redondeo de la siguiente cuantización (llama.cpp tiene
el mismo efecto entre sus núcleos); el token elegido es el mismo.

**Sin medir aquí:** la gráfica de verdad. En esta máquina solo hay Vulkan por software (llvmpipe), donde los shaders
dan los mismos números pero no se puede medir la velocidad ni el reparto (por eso el reparto está apagado con
gráficas integradas o por software). El reparto original usa CUDA y solo funciona con NVIDIA Blackwell; aquí se copió su forma de
repartir y trocear, y el cálculo va con Vulkan (NVIDIA, AMD e Intel).

## ⚡ Escribir y pensar más deprisa (2.4)

Escribir es leer los pesos activos del modelo una vez por token, así que **tok/s ≈ ancho de banda de memoria ÷ MB
activos por token**. Eso marca el techo, y es lo que decide si 300 tok/s es posible en un equipo:

| Equipo (ejemplo) | Ancho de banda | Modelo | MB activos/token | Techo aproximado |
| --- | --- | --- | --- | --- |
| Este banco (2 núcleos) | 26 GB/s | MoE 1,6B (0,5B activos) | 344 | ~75 tok/s (hoy ~37) |
| PC de ~700 €, solo RAM DDR5 | ~60 GB/s | MoE 30B (3B activos, Q4) | ~1 700 | ~35 tok/s |
| PC de ~700 € con gráfica de ~450 GB/s | ~450 GB/s | MoE con 3B activos en la gráfica | ~1 700 | ~260 tok/s |

Cambios de la 2.4:

- **Escritura especulativa con el motor propio (n-gramas, sin modelo extra).** Se busca en lo ya escrito (prompt y
  respuesta) cómo siguió la última vez la misma frase y se comprueban esos tokens de golpe, leyendo los pesos una vez.
  Con las mismas probabilidades de siempre: solo se aceptan tokens que el modelo habría elegido. Si falla, deja de
  intentarlo un rato (cada vez más largo), así que cuesta poco cuando no acierta. Se apaga con `--sin-especulativa`;
  `--borrador N` cambia los tokens por comprobación (6 por defecto). Desde la 3.7 también con capas recurrentes.
- **Muestreo sin ordenar todo el vocabulario** (los k mejores de una pasada, en vez de ordenar 150 000 logits por token).

**Medido aquí** (banco MoE de 1 GB, 2 núcleos, solo CPU, tandas intercaladas; esta máquina varía hasta ±20 %):

| | cece 2.4 | llama.cpp |
| --- | --- | --- |
| Escribir, token a token | 37-40 tok/s | 35-37 tok/s (empate) |
| Escribir, con texto repetitivo (n-gramas) | ~54 tok/s | - |
| Leer prompt de 128 tokens | 224-242 tok/s | 260-270 tok/s (llama.cpp algo más rápido) |

La corrección se comprobó así: con los kernels en coma flotante la salida es idéntica con y sin especulativa en
Qwen2, Qwen3, Qwen3 MoE y DeepSeek. Con los kernels cuantizados (los normales) el lote y el token a token difieren en el
redondeo, como en llama.cpp, y en un modelo de prueba con pesos al azar eso cambia algún token.

**No medido:** el efecto en texto real (los modelos de prueba son pesos al azar: aciertan o fallan por casualidad), ni
en una gráfica real. **Pendiente:** kernels AVX-512/VNNI (esta CPU los tiene, el motor propio usa AVX2) y 300 tok/s
no se alcanzan en esta máquina: hace falta ancho de banda (gráfica) o menos MB activos por token.

## 🧠 Memoria (2.3)

Los modelos ahora tienen dos memorias, y funcionan con los dos motores:

| Memoria | Qué guarda | Cómo se usa |
| --- | --- | --- |
| **De la conversación** (contexto) | Lo que el modelo ya leyó de cada chat (caché K/V y estado recurrente) | Al continuar el chat (`--continuar`, `/abrir`) no se vuelve a leer: se ve como «⚡ Contexto recuperado». Se guardan los 4 últimos chats |
| **A largo plazo** | Lo que le pides recordar, común a todos los modelos y chats | Se añade a las instrucciones de sistema |

En el chat:

- `/recordar TEXTO` · `/memoria` (ver la lista) · `/olvidar N`, `/olvidar TEXTO` o `/olvidar todo`
- En lenguaje natural: «recuerda que vivo en Madrid», «olvida que…». Se apunta y el mensaje llega al modelo.
- `--sin-memoria` la apaga en esa sesión. Se guarda en `UserAndChats/memoria.json` (como mucho 60 datos de 400 letras, para no
  gastar el contexto; si se pasa, se olvida lo más antiguo).

**Comprobado** (modelos de prueba pequeños, solo CPU): con el contexto recuperado la respuesta sale idéntica a releer
la conversación entera en Qwen3 MoE, Qwen3.5 (capas recurrentes), Qwen3.5 MoE y DeepSeek (MLA); un archivo de contexto
cortado o de otro modelo se ignora y se relee. Si cambias la memoria a largo plazo, el principio del prompt cambia y esa
vez se relee el chat (después vuelve a reutilizarse). Un contexto guardado ocupa lo que el K/V del modelo con los tokens
usados (cientos de MB en chats largos).

## Leer, pensar y escribir más rápido (1.3)

**Leer**
- **Continuar un chat sin releerlo.** Al salir (`/salir`, Ctrl+C, `/nuevo`, `/abrir`) se guarda el contexto del modelo
  (KV y estado) en `contexto/`. Con `chat --continuar` o `/abrir` se recupera y solo se lee lo nuevo. Un chat de 1.950
  tokens tardó **2,6 s** en continuar en vez de **12,7 s** (CPU de 2 núcleos). Se guardan los de los 4 últimos chats y
  no sirven si cambia el modelo o el contexto.
- **Contexto lleno sin releerlo todo en cada turno.** Antes, con el contexto lleno, cada mensaje cambiaba el principio
  del chat y había que leerlo entero otra vez. Ahora, cuando toca olvidar, olvida hasta dejar el 60 % libre y sigue
  dejando fuera lo mismo: se relee una vez cada varios turnos. En la prueba, de leer todo el chat en cada turno pasó a
  leer 100 tokens una vez cada 4 turnos.
- **Lotes de 2.048 tokens para leer el prompt** cuando los expertos están en la RAM y hay GPU (si el cálculo extra no
  quita más del 30 % de la caché de expertos). La caché de expertos solo actúa con lotes de hasta 32 tokens; con más,
  llama.cpp sube los expertos a la GPU en cada pasada, y con lotes 4 veces más grandes lo hace 4 veces menos.
  `--lote N` para elegirlo tú.
- **Carga con E/S directa** de los modelos que ocupan más de media RAM: no pasan por la caché de disco del sistema
  (que los duplicaría en la RAM). `--carga dio` para forzarlo.

**Pensar**
- **Niveles de razonamiento** (`--pensar NIVEL`, `/pensar NIVEL` en el chat o `cece config pensar NIVEL`). Cada
  nivel son los tokens que puede pensar como mucho; al llegar, el motor cierra el `<think>` con una frase y el modelo
  responde.

  | Nivel | Tokens de razonamiento | Contexto con el que abre el chat |
  | --- | --- | --- |
  | `bajo` | 1.024 | 8.192 |
  | `medio` | 4.096 | 8.192 |
  | `alto` (por defecto) | 12.000 | 18.432 |
  | `extra` | 20.000 | 26.624 |
  | `max` | 56.000 | 62.464 |
  | un número | esos tokens | los tokens + 6.144 |
  | `personalizado` | eliges la entrada y la salida | entrada + salida |
  | `xmax` | sin límite y repasa (ver abajo) | 32.768 |
  | `no` | responde directamente | el normal |

  - **personalizado:** `--pensar personalizado --entrada 8000 --salida 16000`, o solo `--entrada` y `--salida`, o
    `/pensar personalizado 8000 16000` en el chat. La entrada son los tokens para leer (prompt e historial): si el chat
    crece, se olvidan los mensajes más antiguos. La salida son los tokens que escribe cada respuesta (razonar y
    responder): de ella, una cuarta parte (entre 256 y 4.096) se guarda para la respuesta y el resto es para pensar.
  - **El contexto se ajusta solo** al nivel si no pides `--contexto`, sin pasar de lo que admite el modelo ni del
    40 % de la RAM libre para su memoria (la del motor propio va en float y ocupa más). Si no llega, el chat lo dice y
    el modelo piensa hasta donde quepa; un personalizado que no cabe se reduce en proporción.
  - El nivel también se pasa a la plantilla (`reasoning_effort`: low hasta 1.024, medium hasta 4.096, high a partir de
    ahí) para los modelos que lo entienden.
- **xmax** (`--pensar xmax` o `/pensar xmax`): sin límite de tokens y **pensando más** de lo que el modelo pensaría
  solo:
  - cuando el modelo intenta cerrar el razonamiento (`</think>`), el motor cambia ese cierre por
    *"Wait, let me think about this more carefully and double-check my reasoning."* y el modelo repasa lo pensado
    (hasta 2 veces). Es el *budget forcing* del trabajo s1, que mejora las respuestas difíciles;
  - pide a la plantilla el esfuerzo máximo (`reasoning_effort: high`) y añade al mensaje de sistema que razone paso a
    paso, pruebe varios enfoques y compruebe la respuesta;
  - abre el chat con 32.768 tokens de contexto (si la memoria da; si no, menos) y deja la mitad libre para pensar.

  Tarda más en responder: es para preguntas difíciles. Los repasos funcionan con los modelos cuyo cierre del
  razonamiento es un solo token (Qwen3 y siguientes, DeepSeek…); en los demás, xmax es sin límite + esfuerzo máximo.

**Escribir**
- **La cabeza MTP adivina más cuando está segura:** borradores de hasta 6 tokens (3 en modelos con memoria recurrente),
  y deja de adivinar cuando su confianza baja del 60 % (75 % con los expertos en la RAM, donde comprobar tokens de más
  cuesta más).

## Velocidad (1.2)

- **Decodificación especulativa.** El modelo adivina varios tokens y los comprueba todos en una sola pasada:
  - **cabeza MTP** de Qwen3.5/3.6/3.8, GLM, DeepSeek…, venga dentro del GGUF o aparte (`mtp-…gguf`, se descarga sola al
    instalar);
  - **n-gramas**: cuando la respuesta repite algo ya escrito (código que se reescribe, citas, el razonamiento que se
    repite en la respuesta) copia el trozo de golpe.

  Por defecto (`--especulativa auto`) **se mide en marcha** si compensa en tu equipo: alterna tandas con y sin borrador
  y se queda con la más rápida. Si la cabeza MTP acierta menos del 25 %, se descarga y libera su memoria. Con los
  expertos de un MoE en la RAM, comprobar varios tokens despierta más expertos, así que allí puede no compensar:
  el motor lo detecta solo.
- **Modelos híbridos (Qwen3.5 y siguientes):** su memoria recurrente no se puede recortar, y antes se releía toda la
  conversación en cada turno. Ahora guarda un checkpoint al final de tu mensaje y solo lee lo nuevo.
- **~280 MB menos de VRAM** con vocabularios de 150k: llama.cpp reservaba sitio para 512 filas de logits que nunca se
  usan. Esa VRAM pasa a la caché de expertos.
- **Expertos en la RAM con GPU:** se leen a RAM fijada (*pinned*) en vez de mapearlos; así suben a la GPU más deprisa
  (lo que recomienda llama.cpp). Si el sistema no da esa memoria, vuelve a mapear.
- **Hilos:** para generar usa solo los núcleos rápidos (en Intel híbridos los núcleos E frenan a todos); para leer el
  prompt, todos. Un grupo de hilos fijo evita crear hilos en cada token (binarios sin OpenMP, como en macOS).
- **Solo CPU:** si sobra RAM, el KV va en 16 bits: el prompt se lee un 18 % más rápido.

Medido en una CPU de 2 núcleos con un MoE sintético de 1 GB (Q4_K_M, 64 expertos), `bench --rep 3`:

| | Lectura del prompt | Generación |
| --- | ---: | ---: |
| `llama-bench` (referencia) | 291 tok/s | 39–43 tok/s |
| cece 1.1 | 250 tok/s | 39–45 tok/s |
| cece 1.2 sin especulativa | 287–295 tok/s | 37–38 tok/s |
| cece 1.2 con n-gramas, texto que se repite | 288 tok/s | 82–95 tok/s |

En la CPU la generación ya iba a la par de llama.cpp (la limita la velocidad de la RAM). Lo que sube es la lectura del
prompt y, cuando el texto se repite, la generación. Con texto nuevo los n-gramas no ayudan y el control automático los
deja apagados. Las ganancias de la cabeza MTP y de la caché de expertos dependen de la GPU y del modelo, y no las he
podido medir aquí.

Con muestreo voraz, el texto con especulativa es el mismo salvo donde dos tokens casi empatan: evaluar varios tokens
en un lote cambia el último decimal (pasa igual en llama.cpp; lo comprobé con su ejemplo `speculative-simple`).

Opciones: `--especulativa auto|mtp|ngram|no` (o `--sin-especulativa`), `--borrador 3`, `--kv auto|q8|f16`,
`--carga auto|mmap|ram`, `--hilos N`. En el chat, `--verbose` enseña cuántos tokens del prompt se leen y cuántos se
reutilizan.
