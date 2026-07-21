//! Future signed-release acquisition primitive.
//!
//! No production release endpoint or trusted key is configured in the alpha
//! GUI. This client still establishes the fail-closed transport contract:
//! HTTPS only, normal rustls certificate verification, no redirects, bounded
//! responses, and no credentials in URLs.

use std::time::Duration;

use thiserror::Error;

#[derive(Clone)]
pub struct ReleaseClient {
    client: reqwest::Client,
}

impl ReleaseClient {
    pub fn new() -> Result<Self, ReleaseError> {
        let client = reqwest::Client::builder()
            .https_only(true)
            .redirect(reqwest::redirect::Policy::none())
            .connect_timeout(Duration::from_secs(10))
            .timeout(Duration::from_secs(30))
            .user_agent(concat!("chain-watcher-flasher/", env!("CARGO_PKG_VERSION")))
            .build()
            .map_err(ReleaseError::Client)?;
        Ok(Self { client })
    }

    pub async fn fetch_bounded(
        &self,
        url: &str,
        byte_limit: usize,
    ) -> Result<Vec<u8>, ReleaseError> {
        if byte_limit == 0 {
            return Err(ReleaseError::InvalidLimit);
        }
        let parsed = reqwest::Url::parse(url).map_err(|_| ReleaseError::InvalidUrl)?;
        if parsed.scheme() != "https"
            || parsed.host_str().is_none()
            || !parsed.username().is_empty()
            || parsed.password().is_some()
        {
            return Err(ReleaseError::InvalidUrl);
        }

        let mut response = self
            .client
            .get(parsed)
            .send()
            .await
            .map_err(ReleaseError::Request)?;
        if !response.status().is_success() {
            return Err(ReleaseError::Http(response.status().as_u16()));
        }
        if response
            .content_length()
            .is_some_and(|length| length > byte_limit as u64)
        {
            return Err(ReleaseError::ResponseTooLarge);
        }
        let mut bytes = Vec::new();
        while let Some(chunk) = response.chunk().await.map_err(ReleaseError::Request)? {
            if bytes.len().saturating_add(chunk.len()) > byte_limit {
                return Err(ReleaseError::ResponseTooLarge);
            }
            bytes.extend_from_slice(&chunk);
        }
        Ok(bytes)
    }
}

#[derive(Debug, Error)]
pub enum ReleaseError {
    #[error("release HTTP client initialization failed: {0}")]
    Client(reqwest::Error),
    #[error("release URL must be HTTPS and must not contain credentials")]
    InvalidUrl,
    #[error("response byte limit must be nonzero")]
    InvalidLimit,
    #[error("release request failed: {0}")]
    Request(reqwest::Error),
    #[error("release server returned HTTP {0}")]
    Http(u16),
    #[error("release response exceeds configured byte limit")]
    ResponseTooLarge,
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn constructs_fail_closed_https_client() {
        assert!(ReleaseClient::new().is_ok());
    }
}
