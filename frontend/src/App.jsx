import React, { useCallback, useEffect, useState } from 'react';
import DashboardPage from './pages/DashboardPage';
import RepositoryPage from './pages/RepositoryPage';
import HistoryPage from './pages/HistoryPage';
import ReportPage from './pages/ReportPage';
import { fetchRecentReports, fetchReport, fetchStats } from './services/api';

export default function App() {
  const [page, setPage] = useState('dashboard'); // 'dashboard' | 'repository' | 'history' | 'report'
  const [stats, setStats] = useState(null);
  const [recentReports, setRecentReports] = useState([]);
  const [activeReport, setActiveReport] = useState(null);
  const [navError, setNavError] = useState('');

  const refreshGlobalData = useCallback(async () => {
    try {
      const [s, r] = await Promise.all([fetchStats(), fetchRecentReports(50)]);
      setStats(s);
      setRecentReports(Array.isArray(r) ? r : []);
    } catch {
      // Individual views surface load errors cleanly
    }
  }, []);

  useEffect(() => {
    refreshGlobalData();
  }, [refreshGlobalData]);

  function navigateTo(nextPage) {
    setNavError('');
    setPage(nextPage);
  }

  function handleReportReady(report) {
    setNavError('');
    setActiveReport(report);
    setPage('report');
    refreshGlobalData();
  }

  async function handleOpenReport(reportId) {
    setNavError('');
    try {
      const rep = await fetchReport(reportId);
      setActiveReport(rep);
      setPage('report');
    } catch (err) {
      setNavError(err.message || 'Could not load report.');
    }
  }

  return (
    <div>
      <header className="topbar">
        <div className="topbar-inner">
          <button
            type="button"
            className="brand"
            onClick={() => navigateTo('dashboard')}
          >
            ScholarTrace
          </button>

          <nav className="nav-links" aria-label="Main navigation">
            <button
              type="button"
              className={`nav-btn ${page === 'dashboard' ? 'active' : ''}`}
              aria-current={page === 'dashboard' ? 'page' : undefined}
              onClick={() => navigateTo('dashboard')}
            >
              New analysis
            </button>
            <button
              type="button"
              className={`nav-btn ${page === 'repository' ? 'active' : ''}`}
              aria-current={page === 'repository' ? 'page' : undefined}
              onClick={() => navigateTo('repository')}
            >
              Repository
            </button>
            <button
              type="button"
              className={`nav-btn ${page === 'history' ? 'active' : ''}`}
              aria-current={page === 'history' ? 'page' : undefined}
              onClick={() => navigateTo('history')}
            >
              History
            </button>
          </nav>
        </div>
      </header>

      <main className="page-container">
        {navError && (
          <div className="page-narrow">
            <div className="notice notice-error" role="alert">
              {navError}
            </div>
          </div>
        )}

        {page === 'dashboard' && (
          <DashboardPage
            stats={stats}
            recentReports={recentReports}
            onReportReady={handleReportReady}
            onOpenReport={handleOpenReport}
            onNavigate={navigateTo}
          />
        )}

        {page === 'repository' && (
          <RepositoryPage stats={stats} onCorpusChanged={refreshGlobalData} />
        )}

        {page === 'history' && (
          <HistoryPage
            reports={recentReports}
            onOpenReport={handleOpenReport}
            onNavigate={navigateTo}
          />
        )}

        {page === 'report' && (
          <ReportPage
            report={activeReport}
            onNavigate={navigateTo}
            onCorpusChanged={refreshGlobalData}
          />
        )}
      </main>
    </div>
  );
}
