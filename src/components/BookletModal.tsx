import { useEffect, useRef, useState } from 'react';
import { assetUrl, BOOKLET_PAGES, GREMLIN_BOOKLET_PAGES } from '../data/cards';

export type BookletSection = 'coop' | 'gremlin';

interface BookletModalProps {
  open: boolean;
  initialPage?: number;
  initialSection?: BookletSection;
  onClose: () => void;
}

export function BookletModal({
  open,
  initialPage = 1,
  initialSection = 'coop',
  onClose,
}: BookletModalProps) {
  const [section, setSection] = useState<BookletSection>(initialSection);
  const pages = section === 'gremlin' ? GREMLIN_BOOKLET_PAGES : BOOKLET_PAGES;
  const [pageIdx, setPageIdx] = useState(
    Math.max(0, Math.min(pages.length - 1, initialPage - 1)),
  );
  const bodyRef = useRef<HTMLDivElement | null>(null);

  useEffect(() => {
    if (open) {
      const targetPages = initialSection === 'gremlin' ? GREMLIN_BOOKLET_PAGES : BOOKLET_PAGES;
      setSection(initialSection);
      setPageIdx(Math.max(0, Math.min(targetPages.length - 1, initialPage - 1)));
    }
  }, [open, initialPage, initialSection]);

  // Prevent background tabletop scroll-chaining while reading the rulebook on mobile
  useEffect(() => {
    if (!open) return;
    const prevOverflow = document.body.style.overflow;
    document.body.style.overflow = 'hidden';
    return () => {
      document.body.style.overflow = prevOverflow;
    };
  }, [open]);

  // Reset modal scroll position whenever switching pages or tabs
  useEffect(() => {
    if (open && bodyRef.current) {
      bodyRef.current.scrollTop = 0;
    }
  }, [open, pageIdx, section]);

  useEffect(() => {
    if (!open) return;
    const onKey = (e: KeyboardEvent) => {
      if (e.key === 'Escape') onClose();
      if (e.key === 'ArrowRight') setPageIdx((p) => Math.min(pages.length - 1, p + 1));
      if (e.key === 'ArrowLeft') setPageIdx((p) => Math.max(0, p - 1));
    };
    window.addEventListener('keydown', onKey);
    return () => window.removeEventListener('keydown', onKey);
  }, [open, onClose, pages.length]);

  if (!open) return null;

  const safeIdx = Math.max(0, Math.min(pages.length - 1, pageIdx));
  const current = pages[safeIdx];

  const switchSection = (next: BookletSection) => {
    setSection(next);
    setPageIdx(0);
  };

  return (
    <div
      className="modal-backdrop booklet-modal-backdrop"
      data-testid="booklet-modal"
      onClick={onClose}
      role="dialog"
      aria-modal="true"
      aria-label={section === 'gremlin' ? 'Official Balagan Gremlin Rulebook' : 'Official Cooperative Rulebook'}
    >
      <div className="modal-card booklet-modal-card" onClick={(e) => e.stopPropagation()}>
        <div className="modal-header booklet-modal-header">
          <div className="booklet-header-text">
            <h2 className="modal-title">
              {section === 'gremlin'
                ? 'Official Balagan Gremlin Rulebook (8 Pages)'
                : 'Official Cooperative Rulebook (12 Pages)'}
            </h2>
            <div className="booklet-page-subtitle" data-testid="booklet-page-label">
              Page {current.page} of {pages.length} — {current.title}
            </div>
          </div>
          <button type="button" className="modal-close-btn" data-testid="modal-close-btn" onClick={onClose}>
            Close
          </button>
        </div>

        <div className="booklet-controls-bar">
          <div
            role="tablist"
            aria-label="Rulebook section"
            className="booklet-section-tabs"
          >
            <button
              type="button"
              role="tab"
              aria-selected={section === 'coop'}
              data-testid="booklet-tab-coop"
              className={`btn btn-sm ${section === 'coop' ? 'btn-primary' : 'btn-secondary'}`}
              onClick={() => switchSection('coop')}
            >
              Cooperative Rulebook (12p)
            </button>
            <button
              type="button"
              role="tab"
              aria-selected={section === 'gremlin'}
              data-testid="booklet-tab-gremlin"
              className={`btn btn-sm ${section === 'gremlin' ? 'btn-primary' : 'btn-secondary'}`}
              onClick={() => switchSection('gremlin')}
            >
              Balagan Gremlin (8p)
            </button>
          </div>

          <label className="booklet-mobile-select-wrap">
            <span>Page:</span>
            <select
              className="booklet-mobile-select"
              value={safeIdx}
              onChange={(e) => setPageIdx(Number(e.target.value))}
            >
              {pages.map((p, idx) => (
                <option key={`${section}-${p.page}`} value={idx}>
                  p.{p.page} — {p.title}
                </option>
              ))}
            </select>
          </label>
        </div>

        <div className="modal-body booklet-modal-body" ref={bodyRef}>
          <div className="booklet-layout">
            <nav className="booklet-toc" aria-label="Rulebook pages">
              {pages.map((p, idx) => (
                <button
                  key={`${section}-${p.page}`}
                  type="button"
                  className={`booklet-toc-btn ${idx === safeIdx ? 'active' : ''}`}
                  onClick={() => setPageIdx(idx)}
                >
                  p.{p.page} — {p.title}
                </button>
              ))}
            </nav>

            <div className="booklet-stage">
              <img
                key={current.image}
                src={assetUrl(current.image)}
                alt={`Rulebook Page ${current.page}: ${current.title}`}
                className="booklet-page-img"
              />
            </div>
          </div>
        </div>

        <div className="booklet-footer">
          <div className="booklet-nav-bar">
            <button
              type="button"
              data-testid="booklet-prev-btn"
              className="btn btn-secondary btn-sm"
              disabled={safeIdx === 0}
              onClick={() => setPageIdx((p) => Math.max(0, p - 1))}
            >
              ← Previous
            </button>
            {section === 'coop' ? (
              <>
                <button
                  type="button"
                  data-testid="booklet-cover-btn"
                  className="btn btn-ghost btn-sm"
                  onClick={() => setPageIdx(0)}
                >
                  Cover (p.1)
                </button>
                <button
                  type="button"
                  data-testid="booklet-kids-btn"
                  className="btn btn-ghost btn-sm"
                  onClick={() => setPageIdx(10)}
                >
                  Kid’s Guide (p.11)
                </button>
                <button
                  type="button"
                  className="btn btn-ghost btn-sm"
                  onClick={() => setPageIdx(11)}
                >
                  Quick Ref (p.12)
                </button>
              </>
            ) : (
              <>
                <button
                  type="button"
                  className="btn btn-ghost btn-sm"
                  onClick={() => setPageIdx(0)}
                >
                  Cover (p.1)
                </button>
                <button
                  type="button"
                  className="btn btn-ghost btn-sm"
                  onClick={() => setPageIdx(3)}
                >
                  Setup (p.4)
                </button>
                <button
                  type="button"
                  className="btn btn-ghost btn-sm"
                  onClick={() => setPageIdx(6)}
                >
                  Dials (p.7)
                </button>
                <button
                  type="button"
                  className="btn btn-ghost btn-sm"
                  onClick={() => setPageIdx(7)}
                >
                  Quick Ref (p.8)
                </button>
                <button
                  type="button"
                  className="btn btn-ghost btn-sm"
                  onClick={() => switchSection('coop')}
                >
                  Back to Co-op (12p)
                </button>
              </>
            )}
            <button
              type="button"
              data-testid="booklet-next-btn"
              className="btn btn-primary btn-sm"
              disabled={safeIdx === pages.length - 1}
              onClick={() => setPageIdx((p) => Math.min(pages.length - 1, p + 1))}
            >
              Next →
            </button>
          </div>
        </div>
      </div>
    </div>
  );
}
