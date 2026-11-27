import React, { useCallback, useEffect, useState } from 'react';
import { BookOpen, Cpu, FileCheck2, LayoutDashboard, SearchCheck } from 'lucide-react';
import DashboardPage from './pages/DashboardPage';
import RepositoryPage from './pages/RepositoryPage';
import ReportPage from './pages/ReportPage';
import VisualizerPage from './pages/VisualizerPage';
import { fetchRecentReports, fetchReport, fetchStats } from './services/api';

export default function App() {
  const [page, setPage] = useState('dashboard'); // 'dashboard' | 'repository' | 'report' | 'visualizer'
  const [stats, setStats] = useState(null);
  const [recentReports, setRecentReports] = useState([]);
  const [activeReport, setActiveReport] = useState(null);

  const refreshGlobalData = useCallback(async () => {
    try {
      const [s, r] = await Promise.all([fetchStats(), fetchRecentReports(15)]);
      setStats(s);
      setRecentReports(r);
    } catch {
      // Errors are surfaced cleanly on individual views
    }
  }, []);

  useEffect(() => {
    refreshGlobalData();
  }, [refreshGlobalData]);

  function handleReportReady(report) {
    setActiveReport(report);
    setPage('report');
    refreshGlobalData();
  }

  async function handleOpenReport(reportId) {
    try {
      const rep = await fetchReport(reportId);
      setActiveReport(rep);
      setPage('report');
    } catch (err) {
      alert(err.message || 'Could not load report.');
    }
  }

  return (
    <div>
      <header className="topbar">
        <div className="topbar-inner">
          <div className="brand" onClick={() => setPage('dashboard')}>
            <SearchCheck size={22} color="#60a5fa" />
            <span>ScholarTrace</span>
            <span className="brand-badge">DSA Engine</span>
          </div>

          <nav className="nav-links" aria-label="Main navigation">
            <button
              type="button"
              className={`nav-btn ${page === 'dashboard' ? 'active' : ''}`}
              onClick={() => setPage('dashboard')}
            >
              <LayoutDashboard size={16} /> Dashboard
            </button>
            <button
              type="button"
              className={`nav-btn ${page === 'repository' ? 'active' : ''}`}
              onClick={() => setPage('repository')}
            >
              <BookOpen size={16} /> Repository
              {stats ? ` (${stats.total_papers})` : ''}
            </button>
            <button
              type="button"
              className={`nav-btn ${page === 'report' ? 'active' : ''}`}
              onClick={() => setPage('report')}
              disabled={!activeReport}
            >
              <FileCheck2 size={16} /> Similarity Report
            </button>
            <button
              type="button"
              className={`nav-btn ${page === 'visualizer' ? 'active' : ''}`}
              onClick={() => setPage('visualizer')}
            >
              <Cpu size={16} /> Algorithm Visualizer
            </button>
          </nav>
        </div>
      </header>

      <main className="page-container">
        {page === 'dashboard' && (
          <DashboardPage
            stats={stats}
            recentReports={recentReports}
            onReportReady={handleReportReady}
            onOpenReport={handleOpenReport}
            onNavigate={setPage}
          />
        )}
        {page === 'repository' && <RepositoryPage onCorpusChanged={refreshGlobalData} />}
        {page === 'report' && <ReportPage report={activeReport} onNavigate={setPage} />}
        {page === 'visualizer' && <VisualizerPage />}
      </main>
    </div>
  );
}
