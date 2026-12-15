"""
build_semantic.py -- precompute nearest neighbours for semantic search.

Reads pre-trained GloVe vectors (allowed by the project brief; no LLM or transformer
embeddings) and, for every searchable word, finds its closest words by cosine similarity,
using only words that exist in the index. The engine loads the result at start-up, so no
vectors are kept in RAM at query time and a query pays nothing for the embedding model.

    python scripts/build_semantic.py --index data/full_index [--glove data/glove/glove-wiki-gigaword-100.gz] [--download]

Output: <index>/semantic_neighbors.tsv    word<TAB>neighbour:similarity,neighbour:similarity,...
"""
import argparse, gzip, os, struct, sys, time, urllib.request
import numpy as np

GLOVE_URL = "https://github.com/RaRe-Technologies/gensim-data/releases/download/glove-wiki-gigaword-100/glove-wiki-gigaword-100.gz"


def load_lexicon(path):
    words = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            i, _, w = line.rstrip("\n").partition("\t")
            words.append(w)
    return words


def document_frequencies(barrel_dir, total_words):
    """df of every word, read from the barrel word directories (see DESIGN.md, barrel format)."""
    df = np.zeros(total_words, dtype=np.uint32)
    for name in sorted(os.listdir(barrel_dir)):
        if not (name.startswith("barrel_") and name.endswith(".bin")):
            continue
        with open(os.path.join(barrel_dir, name), "rb") as f:
            head = f.read(32)
            magic, version, barrel_id, first, count, postings, positions = struct.unpack("<8s6I", head)
            if magic != b"BARREL01":
                sys.exit("%s is not a barrel file" % name)
            starts = np.frombuffer(f.read(4 * (count + 1)), dtype="<u4")
        df[first:first + count] = np.diff(starts)
    return df


def open_glove(path):
    return gzip.open(path, "rt", encoding="utf-8") if path.endswith(".gz") else open(path, encoding="utf-8")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--index", default="data/full_index")
    ap.add_argument("--glove", default="data/glove/glove-wiki-gigaword-100.gz")
    ap.add_argument("--download", action="store_true", help="fetch the GloVe file if it is missing")
    ap.add_argument("--neighbours", type=int, default=6)
    ap.add_argument("--min-similarity", type=float, default=0.6)
    ap.add_argument("--min-df", type=int, default=3, help="ignore words in fewer documents")
    ap.add_argument("--max-df-ratio", type=float, default=0.4, help="ignore near-stopwords (in more than this share of documents)")
    a = ap.parse_args()

    if not os.path.exists(a.glove):
        if not a.download:
            sys.exit("GloVe file not found: %s (pass --download, or --glove <file>)" % a.glove)
        os.makedirs(os.path.dirname(a.glove) or ".", exist_ok=True)
        print("Downloading", GLOVE_URL)
        urllib.request.urlretrieve(GLOVE_URL, a.glove)

    t0 = time.time()
    words = load_lexicon(os.path.join(a.index, "lexicon.txt"))
    df = document_frequencies(os.path.join(a.index, "barrels"), len(words))
    with open(os.path.join(a.index, "doc_store_offsets.idx")) as f:
        n_docs = int(f.readline())
    usable = {w: i for i, w in enumerate(words)
              if w.isalpha() and a.min_df <= df[i] <= a.max_df_ratio * n_docs}

    vecs, names = [], []
    with open_glove(a.glove) as f:
        for line in f:
            parts = line.rstrip().split(" ")
            if len(parts) < 10 or parts[0] not in usable:
                continue
            names.append(parts[0])
            vecs.append(np.asarray(parts[1:], dtype=np.float32))
    if not vecs:
        sys.exit("No indexed word has a GloVe vector")
    E = np.vstack(vecs)
    E /= np.linalg.norm(E, axis=1, keepdims=True) + 1e-9
    k = a.neighbours
    print("%d indexed words (df %d..%d) have vectors, dimension %d" % (len(names), a.min_df, int(a.max_df_ratio * n_docs), E.shape[1]))

    out_path = os.path.join(a.index, "semantic_neighbors.tsv")
    written = 0
    with open(out_path + ".tmp", "w", encoding="utf-8") as out:
        for s in range(0, len(names), 2048):
            sims = E[s:s + 2048] @ E.T                       # cosine similarity (rows are unit length)
            for r in range(sims.shape[0]):
                sims[r, s + r] = -1.0                        # not its own neighbour
            top = np.argpartition(-sims, k, axis=1)[:, :k]
            for r in range(sims.shape[0]):
                order = top[r][np.argsort(-sims[r, top[r]])]
                keep = ["%s:%.3f" % (names[j], sims[r, j]) for j in order if sims[r, j] >= a.min_similarity]
                if keep:
                    out.write(names[s + r] + "\t" + ",".join(keep) + "\n")
                    written += 1
    os.replace(out_path + ".tmp", out_path)
    print("Wrote %d words with neighbours to %s in %.1f s" % (written, out_path, time.time() - t0))


if __name__ == "__main__":
    main()
