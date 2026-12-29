<img src="../resources/brand/picannotate.svg" width="48" alt="PicAnnotate logo">

# AI services

Models that see images can write captions and answers, find boxes, sort images and check labels.
They run on your own computers or at a service on the internet. **AI > AI Services** lists both.

| On your computers | On the internet, with your own key |
|---|---|
| Ollama, llama.cpp, LM Studio, vLLM | Google Gemini, OpenAI GPT, Anthropic Claude, OpenRouter, OpenCode Zen, Kilo |
| any other that understands "chat completions" | any other, by its address |

## Your images

- Services on the internet are **off** until you switch one on.
- **Before every run** the program says how many images go to which address, and about what it
  costs, where the service tells its prices.
- **Your key** lies in the password store of your system: Windows Credential Manager, the Mac's
  keychain, or the password store of your Linux desktop. It is in no project, settings file or log.
- **Dataset > Images Stay Here** locks a project: its images go to no service on the internet,
  whatever is switched on. The lock is saved with the project.
- **AI agents** cannot switch a service on, and may use one only when you tick that for it.

What a service does with images is in its own terms; the window links to them. Some models at
OpenRouter or Kilo cost nothing because their makers learn from what you send. Where a service
says so, the window says it too.

## What they can do

| | Where |
|---|---|
| Captions, questions with answers, phrases, text in images | [AI > Write Drafts with AI](DRAFTS.md) |
| Boxes, and classes of whole images | AI > Boxes and Classes by an AI Model |
| Check labels, images and texts, in two steps | [Dataset > Check Quality with AI Models](QUALITY.md#check-quality-with-ai-models) |
| Two answers to choose the better one from | [Dataset > Labelling Screens](SCREENS.md#better-answers) |

**Boxes** from these models are a start, not a measurement. Gemini, Gemma and Qwen3-VL were taught
to give them; others are often beside the object, and the window says so. All of them come as
predictions that you accept or reject.

**On another computer of yours:** Ollama, llama.cpp and LM Studio on a computer that is set up in
[AI > Computers](REMOTE.md) are in the list by themselves, and need not listen to your network.

## Your own model as a server

A model that is no ONNX file, or that runs on another computer, can be a server. **AI > Model
Manager > Add a model server** takes any that speaks the protocol of Label Studio's *ML backends*,
so those that exist work here. For your own model, save the example that the window offers: one
page of Python, in which you replace one function:

```python
def find(image, classes):
    return [("car", 0.9, left, top, right, bottom)]
```

Then use it like any other model: for predictions, tracks, scores and label mistakes. The server
fetches each image from PicAnnotate, so it has to be on this computer or your own network.

## New training images

**AI > New Training Images** has an image model on your computer paint rare cases: fog, snow,
night. It works with the server of [stable-diffusion.cpp](https://github.com/leejet/stable-diffusion.cpp)
(`sd-server`), and with AUTOMATIC1111 or Forge.

- **New surroundings:** your labelled objects stay pixel for pixel, and everything around them is
  painted anew. So the labels still fit.
- **Whole images from words:** without labels.

Look at each one before you keep it: the model may paint a further car into the background, which
then has no label. What you keep goes into a folder and project of its own; *Dataset > Merge
Datasets* puts it together with yours. The images have the tag *AI-made* and are **only used for
training**, never for validation or test, because a score on painted images says nothing.

Image models know little about thermal images. Try colour images first.

## What a run may cost

Before anything is sent, a window says how many images go where and, if the service tells its
prices, what it will cost. There you also say at what amount the run pauses and asks, 2 US dollars
at first; 0 is no limit. At that point nothing more is sent until you choose: go on for as much
again, or stop. What is done is kept.

Only what the service tells can be counted. Some tell neither what an answer cost nor their
prices; their own page does.
