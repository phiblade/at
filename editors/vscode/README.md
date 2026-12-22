# At syntax highlighting

The TextMate grammar highlights the syntax supported by the At compiler. Your editor theme supplies the colors. The extension recognizes At source (`.at`) and generated interfaces (`.ati`), including wrapped imports, generic functions and deferred inputs. For the same grammar on GitHub, install [At syntax for GitHub](https://github.com/phiblade/at-chrome).

## VS Code

On macOS or Linux, run these commands from the repository root to install the extension from your checkout. The link picks up grammar changes when you pull.

```sh
mkdir -p "$HOME/.vscode/extensions"
ln -s "$PWD/editors/vscode" "$HOME/.vscode/extensions/phiblade.at-language"
```

Run **Developer: Reload Window** in VS Code and open `examples/point-demo/src/main.at`. The language indicator should say **At**. If you have the packaged `.vsix`, you can also install it with **Extensions: Install from VSIX…** on any platform.

### Build a VSIX

Run these commands from the repository root with Node.js 24 and npm installed.

```sh
mkdir -p build
(cd editors/vscode && npx --yes @vscode/vsce@3.9.2 package --no-dependencies --skip-license -o ../../build)
```

Install the resulting package with `code --install-extension build/at-language-0.2.17.vsix`.

## Visual Studio on Windows

Copy [at.tmLanguage.json](syntaxes/at.tmLanguage.json) into `%USERPROFILE%\.vs\Extensions\At\Syntaxes\`. Create the folders if needed, then reopen your `.at` file. [Microsoft’s TextMate setup guide](https://learn.microsoft.com/en-us/visualstudio/ide/adding-visual-studio-editor-support-for-other-languages)
