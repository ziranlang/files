type Provider = (request: string) => string | undefined;

export function zx_files_open_text(
  provider: Provider,
  options: unknown,
  limit?: number
): unknown;

export function zx_files_save_text(
  provider: Provider,
  options: unknown,
  name: string,
  text: string
): unknown;

export function zx_files_import_file(
  provider: Provider,
  options: unknown,
  root: string,
  name: string,
  limit: number
): unknown;

export function zx_files_import_stream(
  provider: Provider,
  options: unknown,
  root: string,
  name: string,
  limit: number
): unknown;

export function zx_files_export_file(
  provider: Provider,
  options: unknown,
  root: string,
  name: string,
  suggested: string,
  limit: number
): unknown;

export function zx_files_import_photos(
  provider: Provider,
  options: unknown,
  root: string,
  name: string,
  count: number,
  edge: number,
  preview: number,
  quality: number
): unknown;

export function zx_files_poll_photos(provider: Provider, id: number): unknown;

export function zx_files_poll(provider: Provider, id: number): unknown;

export function zx_files_cancel(provider: Provider, id: number): unknown;

export function zx_files_folder(provider: Provider, options: unknown): unknown;

export function zx_files_entry(
  provider: Provider,
  id: number,
  index: number,
  limit: number
): unknown;
