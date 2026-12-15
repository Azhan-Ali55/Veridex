export default function About() {
  return (
    <div className="container page narrow prose">
      <h1 className="page-title">About Veridex</h1>
      <p>Veridex is a search engine for the U.S. <a href="https://www.federalregister.gov" target="_blank" rel="noopener noreferrer">Federal Register</a>: rules, proposed rules, notices and presidential documents published by federal agencies. The source text is public domain. Everything is indexed and searched locally; no outside search service or language model is involved.</p>

      <h2>The archive</h2>
      <p>Each document carries its title, abstract, full text, publication date, agencies and type. These fields are used both for matching and for ranking, and you can filter or browse by agency, date and category.</p>

      <h2>How it is indexed</h2>
      <p>A lexicon assigns every distinct word an ID. A forward index lists the words of each document, and an inverted index lists, for each word, the documents that contain it together with frequencies and word positions. The inverted index is split into <em>barrels</em>, files that each cover a range of words. A search opens only the barrels holding its words and reads only the parts it needs, so the whole index never has to fit in memory.</p>

      <h2>Keyword search</h2>
      <p>A keyword search is an AND search: every word you type must appear in a result, not necessarily next to each other. Matching ignores case and punctuation. As you type, a prefix tree suggests the most common words that start the same way.</p>

      <h2>Semantic search</h2>
      <p>Semantic search finds documents about the same idea even when they use different words. Each query word is expanded with its nearest neighbours in a table of pre-trained GloVe word vectors (compared by cosine similarity). A document matches when it contains, for every query word, that word or a related one. Related words count less than the word you typed.</p>

      <h2>Ranking</h2>
      <p>Results are scored with BM25 over word frequency, where a match in the title counts three times and one in the abstract twice. Documents whose query words occur close together get a bonus, as do rules and proposed rules and more recent publications. The score shown with each result is this combined value.</p>

      <h2>Adding documents</h2>
      <p>Documents added from the Add page are indexed at once, stored on disk and ranked by the same formula, without rebuilding the archive.</p>
    </div>
  );
}
