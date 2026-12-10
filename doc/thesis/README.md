# Praca inżynierska – tekst (LaTeX)

Oparte na oficjalnym szablonie wieloplikowym Wydziału AEiI Politechniki Śląskiej:
https://github.com/ksiminski/polsl-aei-theses/tree/main/szablony-polskie/szablon-inz-latex/multi-file

Plików `config/settings.tex` i `config/titlepage.tex` nie modyfikujemy (wymóg szablonu).
Własne pakiety i makra dodajemy w `config/my-settings.tex`.

## Struktura
| Plik | Rozdział |
|---|---|
| `main.tex` | dane pracy i kolejność rozdziałów |
| `chapters/00-informacje.tex` | streszczenie, słowa kluczowe (PL/EN) |
| `chapters/01-wstep.tex` | Wstęp |
| `chapters/02-analiza.tex` | Analiza tematu |
| `chapters/03-wymagania.tex` | Wymagania i narzędzia |
| `chapters/04-mechanika.tex` | Konstrukcja mechaniczna i obudowa |
| `chapters/05-elektronika.tex` | Projekt układu elektronicznego |
| `chapters/06-oprogramowanie.tex` | Oprogramowanie |
| `chapters/07-weryfikacja.tex` | Weryfikacja i walidacja |
| `chapters/08-podsumowanie.tex` | Podsumowanie i wnioski |
| `chapters/zal-*.tex` | dodatki: skróty, źródła, lista plików |
| `biblio/biblio.bib` | bibliografia |
| `graf/` | rysunki (najlepiej PDF dla grafiki wektorowej) |

## Kompilacja
pdfLaTeX + BibTeX (biblatex z backendem bibtex):

```
pdflatex main
bibtex main
pdflatex main
pdflatex main
```

albo `make pdflatex`. W VS Code z rozszerzeniem LaTeX Workshop wybierz przepis „pdflatex ➞ bibtex ➞ pdflatex × 2”.
Na Windowsie wystarczy MiKTeX (brakujące pakiety doinstaluje sam przy pierwszej kompilacji).

Komentarze `% TODO` w rozdziałach to materiał i plan treści; usuwamy je w miarę pisania.
