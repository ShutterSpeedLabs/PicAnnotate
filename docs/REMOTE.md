# Heavy work on another computer

The window of PicAnnotate can stay on one computer, a laptop for example, while a stronger
one of yours does the heavy work: AI models, trainings, and models that write or speak. The
two are connected by SSH, which Linux, Windows and macOS have built in. Either of them can be
any of the three.

What runs there: detectors, finding by text and by example, SAM, following objects in videos,
similar images, CLIP, classes of images, reading text, trainings of detectors, of classes of
images and of vision-language models, and servers such as Ollama. **What stays here:** the
window, the project, its images and labels, quality checks and exports.

- [1. Switch SSH on, on the other computer](#1-switch-ssh-on-on-the-other-computer)
- [2. Connect once by hand](#2-connect-once-by-hand)
- [3. Set it up](#3-set-it-up)
- [4. Use it](#4-use-it)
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
  needed after that. It asks for your password there once. You type it into SSH; PicAnnotate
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

On a computer with an NVIDIA card press **Get CUDA There...** after that: it downloads about 2 GB
from pypi.org and makes models much faster.

When this PicAnnotate becomes newer, the window says **Update...**. A training that is at work
there is never ended for that.

## 4. Use it

Choose the computer at the bottom of the window, or in the bar at the bottom of the main window.
A green dot says that it is connected. From then on AI models run there. Everything else stays
as you know it.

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
  on where it was. Drawing never waits.

Agents that use PicAnnotate ([MCP](AGENTS_MCP.md)) can choose between computers that you have set
up (tool `computers`). They cannot add or change one.

## What goes there, and what stays there

- **Images** that a model is asked about, and the dataset of a training. A project that is locked
  with *Images Stay Here* may use your own other computers: the lock is about services on the
  internet.
- They are kept there so that none is sent twice: of the images for models the last 10 GB, of
  trainings everything until you take it away.
- **Take PicAnnotate Away...** removes the program, the images and the trainings there. With
  *Models and Python Too* also the models that came from here and the Python that PicAnnotate
  made. What you installed there yourself stays.
- No port is opened, and nothing of it can be reached from the network but through your SSH.
  The program there does only what is listed above and writes only into folders of its own. The
  one thing from outside that it starts is the training script that lies in your dataset.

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
