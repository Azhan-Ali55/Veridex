export default function Loader({ label = "Searching the archive…" }: { label?: string }) {
  return (
    <div className="loader" role="status">
      <span className="loader-bar" aria-hidden />
      <span>{label}</span>
    </div>
  );
}
