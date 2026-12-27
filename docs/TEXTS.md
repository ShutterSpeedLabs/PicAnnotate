<img src="../resources/brand/picannotate.svg" width="48" alt="PicAnnotate logo">

# Texts

Questions with answers about texts of your own teach a language model what is in them: a handbook,
rules, product sheets. *File > Texts* opens a window for that, and so does *File > Open Folder* on a
folder with nothing but texts (`.txt`, `.md`, `.rst`). The texts are only read.

## Suggest

**Suggest Questions** (Ctrl+D) has a language model read the texts and write questions with their
answers, in English or Hindi. Say how many, for this text or for all, and in *About the texts* what
the model cannot know. Long texts are read in parts and get more questions.

The model runs on your own computer or network: Ollama, llama.cpp, LM Studio or vLLM, as for
[drafts](DRAFTS.md#the-server). Services on the internet are possible when you have
[switched them on](AI_SERVICES.md); you are asked before a text goes there.

What comes back in another language, without an answer or for a second time is left out.

## Check

Suggestions are amber and stay out of every export until you accept or correct them.

| Key | |
|---|---|
| Ctrl+Return | this one is right; on to the next |
| Ctrl+Shift+Return | all of this text are right |
| F8 | the next one to check, in any text |
| Ctrl+N, Ctrl+Delete | a question of your own; delete one |

Compare the answers with the text on the left: a model can also misread.

*Save* writes a project beside the folder (`handbook questions.json` for `handbook`). Opening the
folder again goes on with it.

## Export

| Format | For |
|---|---|
| Chat lines (JSONL) | Gemma, Qwen, Llama and others with TRL, Unsloth, Axolotl or LLaMA-Factory. `dataset_info.json` is for the last |
| Alpaca (JSON) | older scripts: `instruction`, `input`, `output` |
| Table (CSV) | looking through in Excel or LibreOffice |

*Put the text before each question* teaches a model to answer from a text that it is given; without it,
the model learns what the texts say. Some texts are held out for validation, with all of their
questions, so that no answer is known from training.

PicAnnotate writes the files; the training itself is done with one of the programs above.
