# Drafts written by an AI model

*AI > Write Drafts with AI* lets a model on your own computer or network, or an
[AI service](AI_SERVICES.md) that you have switched on, write first versions of captions, questions with answers, and phrases for shapes, and reads the
text in images. You check them and keep what is right.

## The server

PicAnnotate talks to a program that runs the model: Ollama, LM Studio, llama.cpp's
server or vLLM. **Images are only sent to this computer or your own network,** unless you
have switched on a service on the internet; then the window asks before every run. On the workstation the setup script installs Ollama. By hand:

```
ollama pull qwen3.8:27b     # the best that fits a 32 GB card
ollama pull qwen3.5:9b      # quicker
```

In the window choose the service and the model; *Look* asks again which models there are. It must be one that sees images.
*Images at once* helps on a large card when the server allows it; Ollama does with
`OLLAMA_NUM_PARALLEL`. Ollama's usual room for a text, 4096 tokens, is little for pages
full of text: set `OLLAMA_CONTEXT_LENGTH=16384`. The setup script offers both.

## What it writes

| Choice | Result |
|---|---|
| A caption | one or two sentences about the image |
| Questions with answers | about colours, places, actions and conditions. Counting and "is it there" are left to the [questions made from your boxes](TRAINING_DATA.md#questions-made-from-your-boxes), which are always right |
| A phrase for each shape | "the red car on the left", for shapes that have none. Phrases that would fit two shapes are thrown away |
| The text in the image | by the built-in reader, or by the model |

*About the images* tells the model what it cannot see from one image, such as "thermal
images from a car". It is also told your labels, so that captions agree with them.

An answer in the wrong language, one that is there already, or one that cannot be read
is left out, and the window says so.

## The built-in text reader

It reads **Hindi and other languages in the Devanagari script, and English**, needs no
server, and also gives the place of each line, which can become a shape with its words.
These shapes get a class of their own, *text*, which is added when it is first needed;
choose another one in the window if you have it already.
Signs, printed pages and screens read well, tilted or upright. For handwriting, faint
text or other scripts a large AI model is better: choose *the AI model* in the same row.

It is PP-OCRv5 by PaddlePaddle (Apache-2.0), 13 MB.

## Checking them

Drafts are amber in the Text panel and **stay out of training sets until you accept
or correct them**. The panel says how many are left.

| Key | |
|---|---|
| N | the next image with a draft |
| Shift+Y | accept every draft on this image |
| Ctrl+Shift+T | the drafts window |

*AI > Discard All Drafts* removes what nobody has accepted. Who wrote a text, and
when, stays in the project: the terms of some models limit what may be trained on
their output.
