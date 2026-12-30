/* The mods that come with RUT, as rows of the Add list (redeploy_page.inl). */
bool flag(const V &row, const char *key)
{
    const V *v = member(row, key);
    return v && v->IsBool() && v->GetBool();
}
/* What the plate says under the name: what the mod does, or what keeps RUT from installing it. */
std::string bundled_body(const V &mod)
{
    const auto missing = join(member(mod, "missing"), ". ");
    return missing.empty() ? text_of(member(mod, "about")) : missing;
}
bool bundled_shown(const Ui &u, const V &mod)
{
    const auto wanted = lower(u.find);
    return wanted.empty() || lower(text_of(member(mod, "label"))).find(wanted) != std::string::npos ||
           lower(text_of(member(mod, "about"))).find(wanted) != std::string::npos;
}
