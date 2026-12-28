# Heavy work on another computer

The window of PicAnnotate can stay on one computer, a laptop for example, while a stronger
one of yours does the heavy work: AI models, trainings, and models that write or speak. The
two are connected by SSH, which Linux, Windows and macOS have built in. Either of them can be
any of the three.

What runs there: detectors, finding by text and by example, SAM, following objects in videos,
similar images, CLIP, classes of images, reading text, trainings of detectors, of classes of
images and of vision-language models, and servers such as Ollama. **Images, datasets and videos may
lie there too:** you open them in the usual windows, and quality checks and exports of them run
beside them.

- [1. Switch SSH on, on the other computer](#1-switch-ssh-on-on-the-other-computer)
- [2. Connect once by hand](#2-connect-once-by-hand)
- [3. Set it up](#3-set-it-up)
- [4. Use it](#4-use-it)
- [5. Folders of the other computer](#5-folders-of-the-other-computer)
- [What goes there, and what stays there](#what-goes-there-and-what-stays-there)
- [When something does not work](#when-something-does-not-work)

## 1. Switch SSH on, on the other computer

Once, at that computer.

**Ubuntu**, in a terminal:

```bash
sudo apt install openssh-server
sudo systemctl enable --now ssh
hostname -I
```

The last line shows its address, such as `192.168.1.20`.

**Windows 10 or 11**, in PowerShell that was started as administrator:

```powershell
Add-WindowsCapability -Online -Name OpenSSH.Server~~~~0.0.1.0
Set-Service -Name sshd -StartupType Automatic
Start-Service sshd
ipconfig
```

Look for *IPv4 Address*. Windows opens its firewall for SSH by itself, but only for networks
that are set to *Private*: Settings > Network & internet > your network.

**Mac**: System Settings > General > Sharing, and switch on **Remote Login**. The window shows
the address.

Do not open SSH to the internet for this. In your own network it works as it is; from
elsewhere use a VPN such as WireGuard or Tailscale.

## 2. Connect once by hand

In PicAnnotate choose **AI > Computers**, press **Add a Computer** and enter its address and
your user name there.

- **Connect by Hand** opens a terminal. The first time SSH shows the *fingerprint* of the
  computer and asks whether it is the right one. To compare it, type this at the other computer:
  `ssh-keygen -lf /etc/ssh/ssh_host_ed25519_key.pub` (on Windows
  `ssh-keygen -lf C:\ProgramData\ssh\ssh_host_ed25519_key.pub`). When it is the same, answer *yes*.
- **Allow My Key** opens a terminal that puts your *public* key there, so that no password is
  needed after that. It asks which system that computer has, when it was never connected, and for
  your password there once. You type it into SSH; PicAnnotate
  never sees it, and it reads no private key either. If you have no key yet, one is made. When
  you give the key a passphrase, load it into the key agent of your system (`ssh-add`), or
  PicAnnotate cannot use it.

The field *Key file* can stay empty when your key has the usual name (`id_ed25519`). Otherwise
choose the private key there, the file without `.pub`. PicAnnotate only tells SSH its name.

PicAnnotate starts the `ssh` program of your system and uses what that knows. Whatever stands in
`~/.ssh/config` works, also as the address.

## 3. Set it up

**Test** connects, and shows the system and the graphics card. Then PicAnnotate has to be there:

- **It is there already** when you installed the same version, or when the
  [setup script for Ubuntu](WORKSTATION_UBUNTU.md) made it. Test finds it.
- **Set Up...** puts it there after asking, into the folder `picannotate/helper-app` of your
  account. It needs no administrator. Between two computers with the same system PicAnnotate
  copies itself. For another system it takes the file of the published version, after asking, or
  one that you choose: the AppImage or `.deb` for Linux, the setup program for Windows, the
  `.dmg` for a Mac.

Which file is sent follows from the system and the processor that Test has found. It is the same with
and without an NVIDIA card: what a card needs comes afterwards.

### What is there, and what is missing

After Set Up and Test, PicAnnotate looks at what that computer has. When something is missing that you
have not been told of yet, one list opens; **What Is There...** opens it at any time. You tick what you
want and press **Install** once. Nothing is installed without a tick.

| Part | Good for | Size | Ubuntu | Windows | Mac |
|---|---|---|---|---|---|
| NVIDIA's driver | the graphics card | 0.5 GB | in a terminal, asks for your password; restart after it | get it from nvidia.com/drivers there | not needed |
| CUDA | AI models of PicAnnotate, much faster on NVIDIA cards | 1 to 2 GB | by itself | by itself | not needed |
| Python and PyTorch, for detectors | training detectors, keypoints, classes of images | up to 8 GB with an NVIDIA card | by itself | by itself | by itself |
| Python and PyTorch, for vision-language models | training PaliGemma, Gemma 4, Qwen, InternVL, Florence-2 | up to 8 GB with an NVIDIA card | by itself | by itself | by itself |
| Ollama | drafts of captions, questions and answers | 0.2 to 2 GB | in a terminal, asks for your password | by itself | by itself |
| A model for Ollama | the same | 3 to 18 GB, what fits the card | by itself | by itself | by itself |

- **By itself** means: into your account there, without an administrator. Downloads are compared with fixed
  fingerprints. Where there is no Python 3.11 or newer, one is fetched into `~/picannotate/python`
  (31 MB); the system's own is left alone.
- **Your own CUDA is used** when CUDA 13 is installed there, on Windows and on Linux. NVIDIA's installer
  does not bring ONNX Runtime's part for it nor cuDNN, so only these two are fetched: 560 MB on Windows,
  0.7 GB on Linux. Should the models not run with it, the list offers a whole set beside it; yours is not changed.
- **In a terminal** means: a terminal opens that is connected to that computer, with the command
  ready. You type your password there; PicAnnotate never sees it. Then press **Look Again**. This way
  is made for Ubuntu and systems like it. On another Linux install these two parts as usual there.
- **The other computer downloads by itself.** When it has no internet, everything comes through this
  computer and the SSH connection. This computer leads only to pypi.org, pytorch.org, github.com and
  ollama.com, only for an installation that you have begun, and only until that is over. After a break
  of the connection it goes on by itself, when that is back within some minutes. PicAnnotate has to
  stay open for it, and for a terminal its window **What Is There** too. Two things cannot come that
  way: NVIDIA's driver and Ollama's models.
- A download that breaks off, or stands still for half a minute, goes on from where it was. So does
  a file on its way between the two computers, as long as the connection is back within a minute and
  a half.
- **Choose Python...** shows the Pythons and environments that are there already, made by venv or by conda, with
  their version of PyTorch and what each lacks. Those of the usual places are there at once; **Search All
  Drives** goes through every fixed drive, and what it finds is remembered. A tick also shows those inside
  other programs, such as Blender's; better leave these alone. **Use This One** is for one kind of training,
  so detectors and vision-language models can have different ones. **Install What It Lacks...** first says what
  would be new and what would change, and keeps a list of what was there before. It does not replace PyTorch.
  This needs the internet at that computer. The training windows have the same list, also for this computer.
- You can close the window while it installs; it goes on. **What Is There...** shows how far it is.

When this PicAnnotate becomes newer, the window says **Update...**. A training that is at work
there is never ended for that.

## 4. Use it

Choose the computer at the bottom of the window, or in the bar at the bottom of the main window.
From then on AI models run there. Everything else stays as you know it.

**The bar at the bottom always says where AI models run,** also when that is this computer: its
name, its address, the graphics card or the processor, and how much memory of an NVIDIA card is
in use. Green: it works; orange: there is no connection, and the mouse shows why. Left of it
stands what is being done, such as "D-FINE, image 12 of 400". A click offers your other computers.

- **Models:** one that is only on this computer is sent there when it is used for the first time.
  **AI > Model Manager > Download** downloads right there.
- **Results are those that PicAnnotate would have there:** the other computer gets the image files
  themselves and compares the fingerprint of their pixels, so nothing is lost on the way.
- **Trainings:** the same windows as before. The dataset is sent first; of files that were sent
  before only the fingerprint. The Python with PyTorch has to be there; where it is missing, **Make
  It There...** makes one, up to 8 GB. The training goes on when you close the window, or the
  laptop. When you come back, open the training window again: it shows how far it is, and fetches
  the finished model. A training goes on where it was begun, whatever is chosen now.
- **Ollama, llama.cpp and LM Studio** appear in the lists of AI models as "Ollama, on
  Workstation". They need not listen to your network there: what is asked goes through the
  connection. For a speech server or an image server a small button in the field for the address
  offers the other computers.
- **When the connection breaks,** a run over many images waits up to a minute and a half and goes
  on where it was. Drawing never waits. If you open an image that lies on the other computer, the
  canvas says that it is still on its way and shows it when the connection is back; meanwhile you can
  go on with others.

Agents that use PicAnnotate ([MCP](AGENTS_MCP.md)) can choose between computers that you have set
up (tool `computers`). They cannot add or change one.

## 5. Folders of the other computer

As soon as a computer is set up, every window for opening and saving has a switch at the top:
**this computer** or the other one. It shows all folders and disks that your account there may see.
Open images, datasets, videos and projects there, and save projects, exports and reports there.

- **Right-click for more:** copy, rename, delete, new folder. Copy (Ctrl+C) on one computer, change the
  switch, and *Put Down Here* (Ctrl+V) copies files and whole folders to the other one. Deleting
  asks first and uses the bin there; where there is none it asks once more, because then it is for
  good. The home folder and whole disks cannot be deleted.
- **Such paths begin with the name of the computer,** `workstation:/home/anna/images`. You can type them
  too. When you give a computer another name, projects still find their images by the old one.
- **Images come when you look at them,** small pictures for the lists first and the next few images
  ahead. They are kept here, 20 GB at most, the oldest go first. A video is fetched as a whole when
  you open it.
- **Your labels are on both computers.** You save the project on this one, and a copy is put beside the
  images at every save. When you save it there, the copy is here, in *Documents/PicAnnotate
  projects*. Without a connection you can still save here; the copy follows with the next save. A file of
  the same name that is there already is never replaced, nor a copy that somebody has worked on
  since: the new copy gets a number.
- **Large work is done beside the images:** the quality check measures them there. An export to a
  folder there copies them there, and changed images of an export are made there. Models that run
  on the same computer read them there. Only numbers, labels and small pictures travel.
- **What needs the image here** fetches it: exports to a folder here, drafts by Ollama, masks and
  parts of images. A training reads the images here too, and sends them from here.
- Agents see only folders that you allow, as on this computer: AI > Agents (MCP) > Allowed folders.

## What goes there, and what stays there

- **Images** that a model is asked about, and the dataset of a training. A project that is locked
  with *Images Stay Here* may use your own other computers: the lock is about services on the
  internet.
- They are kept there so that none is sent twice: of the images for models the last 10 GB, of
  trainings everything until you take it away.
- **Take PicAnnotate Away...** removes the program, the images and the trainings there. With
  *Models and Python Too* also the models that came from here and the Python that PicAnnotate
  made. What you installed there yourself stays.
- No port is opened, and nothing of it can be reached from the network but through your SSH. The
  program there can do what your account there can do with files, since you browse them through it,
  and nothing more. The one thing from outside that it starts is the training script that lies in
  your dataset.

When no window has been connected for half an hour and nothing is being trained, the program
there ends. It is started again when it is needed.

## When something does not work

| The window says | What to do |
|---|---|
| ... has never been connected to | **Connect by Hand**, see step 2 |
| ... does not accept your SSH key yet | **Allow My Key**, see step 2 |
| ... does not let SSH in | Switch it on, see step 1 |
| ... cannot be reached | Is it switched on, awake and in the same network? On Windows: is the network *Private*? |
| ... shows another fingerprint than before | After a new installation there that is normal. The message says how to take the old one out |
| Models run on the processor, although there is a graphics card | On Windows and Mac you have to be logged in at the screen there; a locked screen is fine. Then press **Test** again after a minute: the card is tried first |
| The system lacks some libraries (Linux) | The message has the line to type there |

## How it works

SSH starts `PicAnnotate --helper-connect` there, which starts `PicAnnotate --helper` where none is
at work, and passes on bytes between the two. The helper belongs to the session of the person who
is logged in, because that is where the graphics card is: on Windows it is started by a task of
the Task Scheduler ("PicAnnotate helper"), on a Mac by `launchctl`. It listens at a pipe that only
the same user can open. That is why it goes on when a connection breaks.

`tests/run_all.sh remote` tests all of it with a second process on the same computer. The build on
GitHub does the same through real SSH servers on Linux, Windows and Mac.
